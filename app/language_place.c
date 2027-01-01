#include "language_place.h"
#include "command_names.h"
#include "syntax_internal.h"
#include <string.h>

/* The way down to the caret: each node that holds it or ends at it. */
typedef struct finder
{
    litryn_language_place *place;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    size_t at;
    size_t holder, node; /* The one reached, a child of `holder`, */
    litryn_syntax_node_info info;
    litryn_language_call call; /* the last call among them, */
    bool valued;               /* whether that is an option's value, */
    bool listed;               /* whether it is in that one's option list, not its body, */
    bool bare;                 /* and in an entry of it without a name. */
    bool dashed;               /* A dash follows the caret, which the name there may go on with. */
} finder;

static bool info_of(const finder *f, size_t node, litryn_syntax_node_info *out)
{
    return litryn_syntax_tree_node(f->syntax, node, out) == LITRYN_OK;
}

static size_t end_of(const litryn_syntax_node_info *info)
{
    return info->start + info->length;
}

static unsigned char byte_at(const finder *f, size_t at)
{
    unsigned char byte = 0;
    (void)litryn_source_copy(f->source, litryn_source_revision(f->source), at, 1, &byte);
    return byte;
}

/* Whether the caret stands in the node reached, a list, a body or a string: before what closes it,
 * or at its end while nothing does. */
static bool within(const finder *f)
{
    litryn_syntax_node_info last;
    return f->at < end_of(&f->info) ||
           (info_of(f, litryn_syntax_last_child(f->syntax, f->node), &last) &&
            last.kind == LITRYN_SYNTAX_MISSING);
}

/* The node's nearest sibling before it that is neither space nor a comment. */
static bool before(const finder *f, size_t node, litryn_syntax_node_info *out)
{
    do
    {
        node = litryn_syntax_previous_sibling(f->syntax, node);
        if (!info_of(f, node, out))
        {
            return false;
        }
    } while (out->kind == LITRYN_SYNTAX_TRIVIA || out->kind == LITRYN_SYNTAX_COMMENT);
    return true;
}

static litryn_result option_named(finder *f, size_t start, size_t length)
{
    litryn_spelling *option = &f->place->option;
    litryn_result r = option->length ? litryn_spelling_add(option, ".") : LITRYN_OK;
    char piece[64];
    for (size_t k = 0; k < length && r == LITRYN_OK; k += sizeof(piece))
    {
        const size_t n = length - k < sizeof(piece) ? length - k : sizeof(piece);
        r = litryn_source_copy(f->source, litryn_source_revision(f->source), start + k, n, piece);
        r = r == LITRYN_OK ? litryn_spelling_append(option, piece, n) : r;
    }
    return r;
}

/* The caret stands within the value of an entry without a name, if in any: the subject's, when it
 * is the first and a built-in command has one. */
static litryn_result subject_named(finder *f)
{
    const litryn_built_in_command *command =
        f->bare && f->place->first ? litryn_language_built_in(f->source, f->place->call.name)
                                   : NULL;
    f->bare = false;
    return command ? litryn_spelling_add(&f->place->option, command->subject) : LITRYN_OK;
}

static void found(finder *f, litryn_language_spot spot, size_t start, size_t end)
{
    f->place->spot = spot;
    f->place->word = (litryn_language_bytes){start, end - start};
}

/* The end of the name that begins at the caret as an entry or a value of `list`, or the caret. */
static size_t name_ahead(const finder *f, size_t list)
{
    litryn_syntax_node_info info;
    for (size_t node = litryn_syntax_child_reaching(f->syntax, list, f->at + 1);
         info_of(f, node, &info) && info.start == f->at && info.length;
         node = litryn_language_child(f->syntax, node))
    {
        if (info.kind == LITRYN_SYNTAX_SYMBOL || info.kind == LITRYN_SYNTAX_NAME ||
            info.kind == LITRYN_SYNTAX_BOOLEAN || info.kind == LITRYN_SYNTAX_NONE_VALUE)
        {
            return end_of(&info);
        }
    }
    return f->at;
}

/* The caret stands in `in`, an option list or a value in it, after the space, the mark or the
 * operator reached: an entry or a value can begin there when that asks for one. */
static void between(finder *f, const litryn_syntax_node_info *in)
{
    litryn_syntax_node_info asks = f->info;
    if ((asks.kind == LITRYN_SYNTAX_TRIVIA && !before(f, f->node, &asks)) ||
        (asks.kind != LITRYN_SYNTAX_TOKEN && asks.kind != LITRYN_SYNTAX_OPERATOR))
    {
        return;
    }
    const unsigned char mark = byte_at(f, end_of(&asks) - 1);
    if (mark == ')' || mark == ']' || mark == '}' || mark == '"')
    {
        return;
    }
    const bool entry = in->kind == LITRYN_SYNTAX_ARGUMENTS || in->kind == LITRYN_SYNTAX_RECORD ||
                       f->place->grouped;
    f->place->first = in->kind == LITRYN_SYNTAX_ARGUMENTS && mark == '(';
    f->place->reckoned = f->place->reckoned || asks.kind == LITRYN_SYNTAX_OPERATOR;
    found(f, entry ? LITRYN_LANGUAGE_OPTION : LITRYN_LANGUAGE_VALUE, f->at,
          name_ahead(f, f->holder));
}

/* The call the node reached is. `\strong{…}` and its like are one too, whose head is one token. */
static bool call_reached(finder *f, bool *wrapper)
{
    *wrapper = false;
    if (litryn_language_call_of(f->syntax, f->node, &f->call))
    {
        return true;
    }
    litryn_syntax_node_info head;
    f->call = (litryn_language_call){.node = f->node,
                                     .whole = {f->info.start, f->info.length},
                                     .arguments = LITRYN_SYNTAX_NONE,
                                     .body = LITRYN_SYNTAX_NONE};
    const size_t first = litryn_language_child(f->syntax, f->node);
    if (!info_of(f, first, &head))
    {
        return false;
    }
    *wrapper = f->info.kind != LITRYN_SYNTAX_SPACE && f->info.kind != LITRYN_SYNTAX_NEWLINE &&
               f->info.kind != LITRYN_SYNTAX_LUA;
    if (*wrapper)
    {
        f->call.name = (litryn_language_bytes){
            head.start + 1, head.length - 1 - (byte_at(f, end_of(&head) - 1) == '{')};
        return true;
    }
    litryn_syntax_node_info name;
    if (info_of(f, litryn_language_after(f->syntax, first), &name))
    {
        f->call.name = (litryn_language_bytes){name.start, name.length};
    }
    return true;
}

/* The caret stands in the name of a command. */
static litryn_result named(finder *f, litryn_language_bytes name)
{
    f->place->called = true;
    found(f, f->listed ? LITRYN_LANGUAGE_VALUE : LITRYN_LANGUAGE_COMMAND, name.start,
          name.start + name.length);
    return f->listed ? subject_named(f) : LITRYN_OK;
}

/* The caret stands in the body of the last call. */
static litryn_result in_body(finder *f)
{
    f->listed = false;
    f->place->list = LITRYN_SYNTAX_NONE;
    return litryn_vector_append(&f->place->around, &f->call, 1);
}

/* The caret stands in a text that is no call's body: an option's value, or `script`. */
static litryn_result in_text(finder *f, bool script)
{
    f->call = (litryn_language_call){.node = f->node,
                                     .whole = {f->info.start, f->info.length},
                                     .arguments = LITRYN_SYNTAX_NONE,
                                     .body = f->node,
                                     .script = script};
    return in_body(f);
}

/* The caret stands in the option list of the last call. */
static void in_list(finder *f)
{
    litryn_language_place *place = f->place;
    /* One of `\strong` and its like is its text's own node, which holds the list too. */
    const litryn_language_call *last = place->around.data;
    if (place->around.length && last[place->around.length - 1].node == f->call.node)
    {
        --place->around.length;
    }
    f->listed = true;
    f->bare = false;
    f->call.arguments = f->node;
    place->call = f->call;
    place->list = f->node;
    place->valued = f->valued;
    place->first = false;
    place->grouped = false;
    place->reckoned = false;
    litryn_spelling_cut(&place->option, 0);
}

/* Whether what the caret is in within `node` is a name and the dash it may go on with, which the
 * syntax has as a sum that lacks a term: an operator stands between spaces. */
static bool unfinished(const finder *f, size_t node)
{
    litryn_syntax_node_info dash;
    return f->dashed &&
           info_of(f, litryn_syntax_child_reaching(f->syntax, node, f->at + 1), &dash) &&
           dash.kind == LITRYN_SYNTAX_OPERATOR && dash.start == f->at;
}

/* Whether the caret stands in the first term of the sum or product `node`, whose operator is in a
 * later line: with the caret's own line not written to its end yet, what follows is read on to. */
static bool ends_line(const finder *f, size_t node)
{
    litryn_syntax_node_info mark = {0};
    for (size_t child = litryn_language_child(f->syntax, node);
         info_of(f, child, &mark) && mark.kind != LITRYN_SYNTAX_OPERATOR;)
    {
        child = litryn_language_after(f->syntax, child);
    }
    size_t at = f->at;
    while (at < mark.start && byte_at(f, at) != '\n')
    {
        ++at;
    }
    return mark.kind == LITRYN_SYNTAX_OPERATOR && at < mark.start;
}

/* The caret stands in a record, a list or a sum's parentheses in a value. */
static litryn_result in_value(finder *f)
{
    const bool name = unfinished(f, litryn_syntax_child_reaching(f->syntax, f->node, f->at));
    f->place->grouped =
        (name || f->info.kind == LITRYN_SYNTAX_SEQUENCE) && byte_at(f, f->info.start) == '(';
    f->place->list =
        f->info.kind == LITRYN_SYNTAX_RECORD || f->place->grouped ? f->node : f->place->list;
    return subject_named(f);
}

/* Goes into the node reached, a child of `holder`: *inside whether the caret's place is further
 * down. */
static litryn_result enter(finder *f, const litryn_syntax_node_info *holder, bool *inside)
{
    litryn_language_place *place = f->place;
    litryn_syntax_node_info info;
    bool wrapper = false;
    *inside = false;
    switch (f->info.kind)
    {
        case LITRYN_SYNTAX_SOURCE:
        case LITRYN_SYNTAX_PARAGRAPH:
        case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
            *inside = true;
            return LITRYN_OK;
        case LITRYN_SYNTAX_SUPERSCRIPT:
        case LITRYN_SYNTAX_SUBSCRIPT:
            *inside = within(f);
            return *inside ? in_text(f, true) : LITRYN_OK;
        case LITRYN_SYNTAX_EMPHASIS:
        case LITRYN_SYNTAX_STRONG:
        case LITRYN_SYNTAX_STRIKE:
        case LITRYN_SYNTAX_UNDERLINE:
        case LITRYN_SYNTAX_CONSTRUCT:
        case LITRYN_SYNTAX_SPACE:
        case LITRYN_SYNTAX_NEWLINE:
        case LITRYN_SYNTAX_LUA:
            if (!call_reached(f, &wrapper))
            {
                return LITRYN_OK;
            }
            f->valued = f->listed;
            if (f->at <= f->call.name.start + f->call.name.length)
            {
                return named(f, f->call.name);
            }
            *inside = !wrapper || within(f);
            return *inside && wrapper ? in_body(f) : LITRYN_OK;
        case LITRYN_SYNTAX_CONTENT:
            *inside = within(f);
            if (*inside && f->listed && holder->kind != LITRYN_SYNTAX_CONSTRUCT)
            {
                return in_text(f, false);
            }
            return *inside ? in_body(f) : LITRYN_OK;
        case LITRYN_SYNTAX_ARGUMENTS:
            *inside = within(f);
            if (*inside)
            {
                in_list(f);
            }
            return LITRYN_OK;
        case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
            *inside = true;
            f->bare = true;
            place->first = holder->kind == LITRYN_SYNTAX_ARGUMENTS && before(f, f->node, &info) &&
                           info.kind == LITRYN_SYNTAX_TOKEN && byte_at(f, info.start) == '(';
            return LITRYN_OK;
        case LITRYN_SYNTAX_BINDING:
            if (!info_of(f, litryn_language_child(f->syntax, f->node), &info) ||
                info.kind != LITRYN_SYNTAX_NAME)
            {
                return LITRYN_OK;
            }
            if (f->at <= end_of(&info))
            {
                found(f, LITRYN_LANGUAGE_OPTION, info.start, end_of(&info));
                return LITRYN_OK;
            }
            *inside = true;
            place->first = false;
            return option_named(f, info.start, info.length);
        case LITRYN_SYNTAX_RECORD:
        case LITRYN_SYNTAX_SEQUENCE:
        case LITRYN_SYNTAX_GROUP:
            *inside = within(f);
            return in_value(f);
        case LITRYN_SYNTAX_UNARY:
        case LITRYN_SYNTAX_BINARY:
            *inside = true;
            if (unfinished(f, f->node) || ends_line(f, f->node))
            {
                return LITRYN_OK;
            }
            place->grouped = false;
            place->reckoned = true;
            return subject_named(f);
        case LITRYN_SYNTAX_SYMBOL:
        case LITRYN_SYNTAX_BOOLEAN:
        case LITRYN_SYNTAX_NONE_VALUE:
            found(f,
                  f->bare || holder->kind == LITRYN_SYNTAX_RECORD || place->grouped
                      ? LITRYN_LANGUAGE_OPTION
                      : LITRYN_LANGUAGE_VALUE,
                  f->info.start, end_of(&f->info));
            return LITRYN_OK;
        case LITRYN_SYNTAX_STRING:
            if (!within(f))
            {
                return LITRYN_OK;
            }
            place->quoted = true;
            found(f, LITRYN_LANGUAGE_VALUE, f->info.start + 1,
                  end_of(&f->info) - (f->at < end_of(&f->info)));
            return subject_named(f);
        case LITRYN_SYNTAX_PROSE_ESCAPE:
        case LITRYN_SYNTAX_ERROR:
            /* A backslash that no command's name follows yet. */
            return f->at == f->info.start + 1 && byte_at(f, f->info.start) == '\\'
                       ? named(f, (litryn_language_bytes){f->at, 0})
                       : LITRYN_OK;
        case LITRYN_SYNTAX_TOKEN:
        case LITRYN_SYNTAX_OPERATOR:
        case LITRYN_SYNTAX_TRIVIA:
            if (f->listed && (f->info.kind == LITRYN_SYNTAX_TRIVIA || f->at == end_of(&f->info)))
            {
                between(f, holder);
            }
            return LITRYN_OK;
        default:
            return LITRYN_OK;
    }
}

static litryn_result go_down(finder *f)
{
    litryn_result r = LITRYN_OK;
    bool inside = info_of(f, f->node, &f->info);
    while (r == LITRYN_OK && inside)
    {
        const litryn_syntax_node_info holder = f->info;
        f->holder = f->node;
        f->node = litryn_syntax_child_reaching(f->syntax, f->holder, f->at);
        inside = info_of(f, f->node, &f->info) && f->info.start < f->at;
        r = inside ? enter(f, &holder, &inside) : r;
    }
    return r;
}

static litryn_result read_at(litryn_allocator allocator, const litryn_source *source,
                             const litryn_syntax_tree *syntax, size_t at, bool dashed,
                             litryn_language_place *out)
{
    *out = (litryn_language_place){.list = LITRYN_SYNTAX_NONE};
    litryn_spelling_init(&out->option, allocator);
    litryn_result r = litryn_vector_init(&out->around, allocator, sizeof(litryn_language_call),
                                         _Alignof(litryn_language_call));
    finder f = {.place = out,
                .source = source,
                .syntax = syntax,
                .at = at,
                .node = litryn_syntax_tree_root(syntax),
                .dashed = dashed};
    r = r == LITRYN_OK ? go_down(&f) : r;
    if (r != LITRYN_OK)
    {
        litryn_language_place_release(out);
    }
    return r;
}

litryn_result litryn_language_place_at(litryn_allocator allocator, const litryn_source *source,
                                       const litryn_syntax_tree *syntax, size_t at,
                                       litryn_language_place *out)
{
    /* A name goes on after a dash, and after a library's own and a dot; the syntax has neither in
     * the name before it is known how: `font-`, `\\house.`. */
    unsigned char last = 0;
    const bool copied =
        at && at <= litryn_source_length(source) &&
        litryn_source_copy(source, litryn_source_revision(source), at - 1, 1, &last) == LITRYN_OK;
    if (copied && (last == '-' || last == '.'))
    {
        const litryn_result r = read_at(allocator, source, syntax, at - 1, last == '-', out);
        const size_t end = r == LITRYN_OK ? out->word.start + out->word.length : 0;
        if (r != LITRYN_OK || (out->word.length && end >= at - 1))
        {
            out->word.length += r == LITRYN_OK && end == at - 1;
            return r;
        }
        litryn_language_place_release(out);
    }
    return read_at(allocator, source, syntax, at, false, out);
}

void litryn_language_place_release(litryn_language_place *place)
{
    litryn_spelling_destroy(&place->option);
    litryn_vector_destroy(&place->around);
}
