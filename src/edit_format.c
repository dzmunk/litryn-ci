/* One property of selected text changed, whatever commands hold it (edit_format.h). The words with
 * the same commands round them are changed together: in the command that writes the property where
 * one holds just them, else by one more option of the \\format that does, else in a command written
 * round them; and what stands among them and gives itself the property is told too. */
#include "edit_format_internal.h"

#include <string.h>

#include "document_config.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

#define NONE LITRYN_FORMAT_NONE

/* What becomes of a command among the words of the run now changed: one command, two, the second
 * in the first, or none. */
typedef struct format_fate
{
    size_t stamp; /* The run it is of. */
    size_t words; /* The run's words in it. */
    size_t count, becomes[2];
    bool listed; /* It is among the run's commands. */
    bool shared; /* Every word of the run stands in it, */
    bool round;  /* which stays round them, a block that holds no other word. */
    bool kept;   /* It gives the property beneath the option it writes. */
    bool beyond; /* What it gives its text is told the property. */
} format_fate;

/* The pieces [first, last) whose words change together, the first `held` of their commands staying
 * round them. */
typedef struct format_run
{
    size_t first, last, held;
    bool line; /* Only a command of their line is written round them. */
} format_run;

typedef struct format_slice
{
    size_t at, count;
} format_slice;

typedef struct format_changer
{
    litryn_format_text *t;
    const litryn_format_change *change;
    size_t serial;      /* Of the change, from one. */
    size_t first, last; /* The pieces it changed the commands of, the selected ones among them. */
    /* A script, a named style or a link shows by the commands alone, not by the evaluated text. */
    bool written, script, style, link;
    litryn_vector old;   /* format_slice: each piece's path as the change found it. */
    litryn_vector whole; /* bool: each piece's paragraph is selected whole, without trouble. */
    litryn_vector runs;  /* format_run, changed in order. */
    litryn_vector fates; /* format_fate, one a command. */
    /* The paragraphs asked last whether their words are pieces of code, by their pieces. */
    size_t coded_from, coded_until;
    bool coded;
    /* The run now changed: its words, whether they are several paragraphs or blocks, and its
     * commands: */
    size_t stamp, words;
    bool several;
    bool code;             /* They are pieces of code and blanks between them, which pass; */
    bool among;            /* Words beside its own show what is asked and stay as they are; */
    litryn_vector outside; /* those that stay round it, outermost first, */
    litryn_vector plain;   /* the same as they become, */
    litryn_vector without; /* and without those that write the property, */
    litryn_vector chain;   /* those of its line that hold its words alone, outermost first, */
    litryn_vector inner;   /* and all among its words, the chain's too. */
} format_changer;

litryn_format_mark litryn_format_mark_of(litryn_format_kind kind)
{
    static const litryn_format_mark marks[LITRYN_FORMAT_SUBSCRIPT + 1] = {
        [LITRYN_FORMAT_UNDERLINE] = {"\\underline{", "underline", "true"},
        [LITRYN_FORMAT_STRONG] = {"\\strong{", "font-weight", "700"},
        [LITRYN_FORMAT_EMPHASIS] = {"\\emph{", "italic", "true"},
        [LITRYN_FORMAT_STRIKE] = {"\\strike{", "strike", "true"},
        [LITRYN_FORMAT_SUPERSCRIPT] = {"^{", "script", "super"},
        [LITRYN_FORMAT_SUBSCRIPT] = {"_{", "script", "sub"}};
    return marks[kind];
}

/* A command of its own outside any \\format, which \\underline is not. */
static bool is_mark(litryn_format_kind kind)
{
    return kind >= LITRYN_FORMAT_STRONG;
}

/* A command of a line that is never parted: what it stands for is one thing. */
static bool never_parted(litryn_format_kind kind)
{
    return kind == LITRYN_FORMAT_LINK || kind == LITRYN_FORMAT_NOBREAK ||
           kind == LITRYN_FORMAT_CALL;
}

/* Whether a command's text is literal, holding no command: it takes what it is told, a mark too, as
 * options of its own. */
static bool literal(litryn_format_kind kind)
{
    return kind == LITRYN_FORMAT_CODE || kind == LITRYN_FORMAT_LISTING;
}

/* A command of a line that takes any property of text as its option. */
static bool takes_options(litryn_format_kind kind)
{
    return kind == LITRYN_FORMAT_FORMAT || kind == LITRYN_FORMAT_LINK || kind == LITRYN_FORMAT_CODE;
}

static bool same_bytes(const litryn_format_text *t, size_t at, size_t length, const void *bytes,
                       size_t other)
{
    return length == other && (!length || !memcmp(litryn_format_bytes_at(t, at), bytes, length));
}

static bool named(const litryn_format_text *t, const litryn_format_option *o, const char *name)
{
    return same_bytes(t, o->name, o->name_length, name, strlen(name));
}

static size_t id_at(const litryn_vector *ids, size_t at)
{
    return ((const size_t *)ids->data)[at];
}

/* The commands as they are written ---------------------------------------------------------- */

/* `length` bytes kept at *at, a NUL past them. */
static litryn_result bytes_put(litryn_format_text *t, const void *bytes, size_t length, size_t *at)
{
    *at = t->bytes.length;
    TRY(litryn_vector_append(&t->bytes, bytes, length));
    return litryn_vector_append(&t->bytes, "", 1);
}

static litryn_result origin_put(litryn_format_text *t, litryn_authored_origin origin, size_t *at)
{
    *at = t->bytes.length;
    TRY(litryn_vector_reserve(&t->bytes, *at + origin.length));
    TRY(litryn_source_copy(t->request.source, t->request.revision, origin.start, origin.length,
                           (unsigned char *)t->bytes.data + *at));
    t->bytes.length += origin.length;
    return litryn_vector_append(&t->bytes, "", 1);
}

/* An option as the source writes it, appended to the command read last. */
static litryn_result option_put(litryn_format_text *t, litryn_format_command *c, const char *name,
                                litryn_authored_origin value, bool subject)
{
    litryn_format_option o = {
        .name_length = strlen(name), .value_length = value.length, .subject = subject};
    TRY(bytes_put(t, name, o.name_length, &o.name));
    TRY(origin_put(t, value, &o.value));
    ++c->option_count;
    return litryn_vector_append(&t->options, &o, 1);
}

/* What says a call's subject or a \\color's one colour, and its whole argument list. */
static litryn_result arguments_of(const litryn_format_text *t, litryn_authored_handle call,
                                  litryn_authored_origin *first, litryn_authored_origin *list)
{
    const litryn_authored_result *const authored = t->request.authored;
    litryn_authored_node_info info;
    *first = *list = (litryn_authored_origin){0};
    TRY(litryn_authored_result_node(authored, call, &info));
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(authored, call, i, &at));
        *list = at.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? at : *list;
    }
    for (size_t i = 0; i < info.entry_count && !first->length; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(authored, call, i, &entry));
        TRY(litryn_authored_result_node(authored, entry.target, &target));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            target.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
        {
            bool named;
            TRY(litryn_options_positional(t->request.source, t->request.source_id, authored,
                                          entry.target, &named, first));
        }
    }
    return LITRYN_OK;
}

/* A command's own options, a \\color's one whatever its form. */
static litryn_result options_read(litryn_format_text *t, litryn_format_command *c,
                                  litryn_authored_handle call)
{
    litryn_vector own;
    TRY(litryn_vector_init(&own, t->request.allocator, sizeof(litryn_option_written),
                           _Alignof(litryn_option_written)));
    litryn_result r = litryn_options_read(t->request.source, t->request.source_id,
                                          t->request.authored, call, &own);
    const litryn_option_written *const o = own.data;
    litryn_authored_origin first = {0};
    litryn_authored_origin list = {0};
    c->locked = r == LITRYN_ERROR_INVALID_ARGUMENT;
    r = c->locked ? LITRYN_OK : r;
    r = r == LITRYN_OK ? arguments_of(t, call, &first, &list) : r;
    const char *const subject = c->kind == LITRYN_FORMAT_FORMAT || c->kind == LITRYN_FORMAT_BLOCK
                                    ? "style"
                                : c->kind == LITRYN_FORMAT_LINK ? "target"
                                                                : NULL;
    for (size_t i = 0; i < own.length; ++i)
    {
        c->locked |= !o[i].name[0] || o[i].value.source_entry;
    }
    if (r != LITRYN_OK || c->locked)
    {
        litryn_vector_destroy(&own);
        return r;
    }
    if (c->kind == LITRYN_FORMAT_COLOR)
    {
        /* \\color(red), \\color(color: red) or a colour's parts, which are its value whole. */
        const bool one = own.length == 1 && !strcmp(o[0].name, "color");
        const litryn_authored_origin value = first.length ? first : one ? o[0].value : list;
        c->locked = !value.length;
        r = c->locked ? LITRYN_OK : option_put(t, c, "color", value, false);
        own.length = 0;
    }
    else if (subject && first.length)
    {
        r = option_put(t, c, subject, first, true);
    }
    for (size_t i = 0; r == LITRYN_OK && i < own.length; ++i)
    {
        r = option_put(t, c, o[i].name, o[i].value, false);
    }
    litryn_vector_destroy(&own);
    return r;
}

static litryn_result paths_read(litryn_format_text *t)
{
    litryn_format_piece *const pieces = t->pieces.data;
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        litryn_format_piece *const p = &pieces[i];
        if (i && pieces[i - 1].scope == p->scope)
        {
            p->path = pieces[i - 1].path;
            p->path_count = pieces[i - 1].path_count;
            continue;
        }
        size_t depth = 0;
        for (size_t s = p->scope; s != NONE; s = litryn_format_scope_at(t, s)->parent)
        {
            ++depth;
        }
        p->path = t->paths.length;
        p->path_count = depth;
        TRY(litryn_vector_reserve(&t->paths, p->path + depth));
        t->paths.length += depth;
        size_t *const path = (size_t *)t->paths.data + p->path;
        for (size_t s = p->scope; s != NONE; s = litryn_format_scope_at(t, s)->parent)
        {
            path[--depth] = s;
        }
    }
    return LITRYN_OK;
}

/* Reads the commands' options and each piece's path, once. */
static litryn_result commands_read(litryn_format_text *t)
{
    if (t->commands.element_size)
    {
        return LITRYN_OK;
    }

    struct
    {
        litryn_vector *vector;
        size_t size, alignment;
    } const owned[] = {
        {&t->options, sizeof(litryn_format_option), _Alignof(litryn_format_option)},
        {&t->paths, sizeof(size_t), _Alignof(size_t)},
        {&t->bytes, 1, 1},
        {&t->commands, sizeof(litryn_format_command), _Alignof(litryn_format_command)}};

    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        TRY(litryn_vector_init(owned[i].vector, t->request.allocator, owned[i].size,
                               owned[i].alignment));
        /* In memory from the start: a place in an empty one, as in the paths of a text without a
         * command, is no offset of a null pointer. */
        TRY(litryn_vector_reserve(owned[i].vector, 1));
    }
    for (size_t i = 0; i < t->scopes.length; ++i)
    {
        const litryn_format_scope *const s = litryn_format_scope_at(t, i);
        litryn_format_command c = {
            .scope = i, .kind = s->kind, .options = t->options.length, .written = true};
        if (s->kind != LITRYN_FORMAT_CALL && s->kind != LITRYN_FORMAT_NOBREAK &&
            !litryn_format_mark_of(s->kind).opening)
        {
            TRY(options_read(t, &c, s->node));
        }
        TRY(litryn_vector_append(&t->commands, &c, 1));
    }
    return paths_read(t);
}

/* What a change asks, and of what ----------------------------------------------------------- */

/* A change that writes a command of its own: a mark, or a link. */
static bool puts_command(const litryn_format_change *change)
{
    return (is_mark(change->mark) || change->mark == LITRYN_FORMAT_LINK) && change->on;
}

/* Whether a command writes `property` itself: *fixed by being what it is, else by the option *at.
 * `of` is the mark asked for, FORMAT for none: a mark whose style gives its text more is a command
 * like others to a change that is not of it. The style of a paragraph's command is none of its
 * text's. */
static bool writes(const litryn_format_text *t, const litryn_format_command *c,
                   const char *property, litryn_format_kind of, bool *fixed, size_t *at)
{
    const litryn_format_mark mark = litryn_format_mark_of(c->kind);
    *fixed = false;
    *at = NONE;
    if (mark.opening)
    {
        *fixed =
            !strcmp(mark.property, property) &&
            (of == c->kind || c->scope == NONE || !litryn_format_scope_at(t, c->scope)->fact.keeps);
        return *fixed;
    }
    if (!strcmp(property, "style") && !takes_options(c->kind) && c->kind != LITRYN_FORMAT_LISTING)
    {
        return false;
    }
    for (size_t i = c->options; i < c->options + c->option_count; ++i)
    {
        if (named(t, litryn_format_option_at(t, i), property))
        {
            *at = i;
            return true;
        }
    }
    return false;
}

static bool command_writes(const format_changer *c, size_t id)
{
    bool fixed;
    size_t at;
    return writes(c->t, litryn_format_command_at(c->t, id), c->change->property, c->change->mark,
                  &fixed, &at);
}

litryn_result litryn_format_scope_writes(litryn_format_text *t, size_t scope, const char *property,
                                         bool *out, const unsigned char **value, size_t *length)
{
    bool fixed;
    size_t at;
    *out = false;
    *value = NULL;
    *length = 0;
    TRY(commands_read(t));
    const litryn_format_command *const c = litryn_format_command_at(t, scope);
    *out = writes(t, c, property, c->kind, &fixed, &at);
    if (at != NONE)
    {
        const litryn_format_option *const o = litryn_format_option_at(t, at);
        *value = litryn_format_bytes_at(t, o->value);
        *length = o->value_length;
    }
    return LITRYN_OK;
}

litryn_result litryn_format_scope_style(litryn_format_text *t, size_t scope,
                                        const unsigned char **value, size_t *length)
{
    *value = NULL;
    *length = 0;
    TRY(commands_read(t));
    const litryn_format_command *const c = litryn_format_command_at(t, scope);
    for (size_t i = c->options; i < c->options + c->option_count; ++i)
    {
        const litryn_format_option *const o = litryn_format_option_at(t, i);
        if (named(t, o, "style"))
        {
            *value = litryn_format_bytes_at(t, o->value);
            *length = o->value_length;
        }
    }
    return LITRYN_OK;
}

/* Whether a command's style, look or definition gives its text the property, beneath an option of
 * its own: *answer whether as asked, *moves by what stands round it. */
static bool command_gives(const format_changer *c, size_t id, litryn_format_answer *answer,
                          bool *moves)
{
    const litryn_format_command *const m = litryn_format_command_at(c->t, id);
    *answer = LITRYN_FORMAT_UNKNOWN;
    *moves = false;
    if (c->written)
    {
        return false;
    }
    if (m->restyled)
    {
        return true;
    }
    if (m->scope == NONE)
    {
        return false;
    }
    const litryn_format_fact *const f = &litryn_format_scope_at(c->t, m->scope)->fact;
    const litryn_format_mark mark = litryn_format_mark_of(m->kind);
    if (mark.opening && !strcmp(mark.property, c->change->property))
    {
        *answer = f->inside;
        return f->keeps && c->change->mark != m->kind;
    }
    *answer = f->given;
    *moves = f->moves;
    return f->gives;
}

static bool command_given(const format_changer *c, size_t id)
{
    litryn_format_answer answer;
    bool moves;
    return command_gives(c, id, &answer, &moves);
}

/* An object of a line, which a link can hold alone. */
static bool is_object(const litryn_format_piece *p)
{
    return p->kind == LITRYN_FORMAT_CARRIED && litryn_authored_handle_is_valid(p->node) &&
           !p->block && !p->apart;
}

bool litryn_format_piece_takes(const litryn_format_text *t, const litryn_format_piece *p,
                               const litryn_format_change *change)
{
    const bool listing =
        p->scope != NONE && litryn_format_scope_at(t, p->scope)->kind == LITRYN_FORMAT_LISTING;
    if (change->mark == LITRYN_FORMAT_LINK)
    {
        /* A link keeps what it holds, source with a problem too. */
        return p->linked ? p->kind != LITRYN_FORMAT_CARRIED || is_object(p)
                         : p->chosen && !listing &&
                               (p->kind == LITRYN_FORMAT_WORDS || p->kind == LITRYN_FORMAT_MATHS ||
                                is_object(p));
    }
    /* A formula is as bold, slanted and high as it is written. */
    const bool maths = !is_mark(change->mark) || change->mark == LITRYN_FORMAT_STRIKE;
    return p->chosen &&
           (p->kind == LITRYN_FORMAT_LISTED || (p->kind == LITRYN_FORMAT_MATHS && maths) ||
            (p->kind == LITRYN_FORMAT_WORDS && !(listing && !strcmp(change->property, "script"))));
}

/* Pieces counted in and out of the commands round them -------------------------------------- */

static void piece_count(format_changer *c, size_t at, bool in)
{
    const litryn_format_text *const t = c->t;
    const litryn_format_piece *const p = litryn_format_piece_at(t, at);
    const size_t *const path = litryn_format_path_at(t, at);
    const bool trouble = p->kind == LITRYN_FORMAT_TROUBLE;
    const size_t picked = litryn_format_piece_takes(t, p, c->change);
    const bool goes = p->kind == LITRYN_FORMAT_CARRIED && !(c->link && is_object(p));
    const size_t solid = trouble || picked || (!p->chosen && !goes);
    const size_t troubled = trouble && !p->linked && at >= t->first && at < t->last;
    for (size_t k = 0; k < p->path_count; ++k)
    {
        litryn_format_command *const m = litryn_format_command_at(t, path[k]);
        if (in)
        {
            m->first = at < m->first ? at : m->first;
            m->last = at + 1 > m->last ? at + 1 : m->last;
        }
        m->solid = in ? m->solid + solid : m->solid - solid;
        m->picked = in ? m->picked + picked : m->picked - picked;
        m->troubled = in ? m->troubled + troubled : m->troubled - troubled;
    }
}

/* The path that ends the paths from `at` on becomes the piece's. */
static void path_set(format_changer *c, size_t piece, size_t at)
{
    litryn_format_piece *const p = litryn_format_piece_at(c->t, piece);
    piece_count(c, piece, false);
    p->path = at;
    p->path_count = c->t->paths.length - at;
    piece_count(c, piece, true);
    c->first = piece < c->first ? piece : c->first;
    c->last = piece + 1 > c->last ? piece + 1 : c->last;
}

static bool path_holds(const litryn_format_text *t, size_t piece, size_t id)
{
    const size_t *const path = litryn_format_path_at(t, piece);
    for (size_t k = 0; k < litryn_format_piece_at(t, piece)->path_count; ++k)
    {
        if (path[k] == id)
        {
            return true;
        }
    }
    return false;
}

/* New commands ------------------------------------------------------------------------------ */

static litryn_result command_put(format_changer *c, litryn_format_command m, size_t *id)
{
    m.solid = m.picked = m.troubled = m.last = 0;
    m.first = NONE;
    *id = c->t->commands.length;
    return litryn_vector_append(&c->t->commands, &m, 1);
}

/* Whether a comment stands in the opening of the command a command stands for. */
static litryn_result command_commented(const litryn_format_text *t, const litryn_format_command *m,
                                       bool *out)
{
    *out = false;
    return m->scope == NONE ? LITRYN_OK : litryn_format_opening_comment(t, m->scope, out);
}

/* A \\format of one option in that option's own form, where it has one. */
static litryn_result command_shorten(const litryn_format_text *t, litryn_format_command *m)
{
    const litryn_format_option *const o = litryn_format_option_at(t, m->options);
    if (m->kind != LITRYN_FORMAT_FORMAT || m->option_count != 1 || o->subject)
    {
        return LITRYN_OK;
    }
    const bool on = same_bytes(t, o->value, o->value_length, "true", 4);
    const bool color = named(t, o, "color");
    const bool strike = named(t, o, "strike");
    bool comment = false;
    if (!color && !(on && (strike || named(t, o, "underline"))))
    {
        return LITRYN_OK;
    }
    TRY(command_commented(t, m, &comment));
    if (!comment)
    {
        m->kind = color    ? LITRYN_FORMAT_COLOR
                  : strike ? LITRYN_FORMAT_STRIKE
                           : LITRYN_FORMAT_UNDERLINE;
        m->option_count = color ? m->option_count : 0;
    }
    return LITRYN_OK;
}

/* The command with the property taken from what it writes, NONE where nothing of it is left: of a
 * link without its target, a \\format of its other options. */
static litryn_result command_without(format_changer *c, size_t id, size_t *out)
{
    litryn_format_text *const t = c->t;
    litryn_format_command m = *litryn_format_command_at(t, id);
    const bool bare = c->link || m.kind == LITRYN_FORMAT_FORMAT || m.kind == LITRYN_FORMAT_BLOCK;
    bool fixed;
    size_t at;
    *out = id;
    if (!writes(t, &m, c->change->property, c->change->mark, &fixed, &at))
    {
        return LITRYN_OK;
    }
    if (fixed || m.kind == LITRYN_FORMAT_COLOR || (bare && m.option_count == 1))
    {
        *out = NONE;
        return LITRYN_OK;
    }
    const size_t from = m.options;
    const size_t count = m.option_count;
    TRY(litryn_vector_reserve(&t->options, t->options.length + count));
    m.options = t->options.length;
    m.option_count = 0;
    m.kind = c->link ? LITRYN_FORMAT_FORMAT : m.kind;
    for (size_t side = 0; side < 2; ++side)
    {
        /* The style a \\format gets from a link goes first in it. */
        for (size_t i = from; i < from + count; ++i)
        {
            litryn_format_option o = *litryn_format_option_at(t, i);
            const bool first = c->link && named(t, &o, "style");
            if (i != at && first == !side)
            {
                o.subject |= first;
                TRY(litryn_vector_append(&t->options, &o, 1));
                ++m.option_count;
            }
        }
    }
    m.written = false;
    m.restyled |= c->style;
    m.change = c->serial;
    TRY(command_shorten(t, &m));
    return command_put(c, m, out);
}

static litryn_result option_make(litryn_format_text *t, const char *name, const void *value,
                                 size_t length, bool subject, litryn_format_option *out)
{
    *out = (litryn_format_option){
        .name_length = strlen(name), .value_length = length, .subject = subject};
    TRY(bytes_put(t, name, out->name_length, &out->name));
    return bytes_put(t, value, length, &out->value);
}

/* Whether a command that writes the property writes what is asked. */
static bool writes_asked(const format_changer *c, const litryn_format_command *m, bool fixed,
                         size_t at)
{
    const litryn_format_change *const change = c->change;
    if (fixed && is_mark(change->mark))
    {
        return change->on ? m->kind == change->mark : m->kind != change->mark;
    }
    if (fixed)
    {
        const char *const value = litryn_format_mark_of(m->kind).value;
        return change->length == strlen(value) && !memcmp(value, change->value, change->length);
    }
    const litryn_format_option *const o = litryn_format_option_at(c->t, at);
    return same_bytes(c->t, o->value, o->value_length, change->value, change->length);
}

/* The command with the property among what it writes: in place of its value, else last, a named
 * style or a link's target first. */
static litryn_result command_with(format_changer *c, size_t id, size_t *out)
{
    litryn_format_text *const t = c->t;
    litryn_format_command m = *litryn_format_command_at(t, id);
    const bool subject = c->link || (c->style && m.kind != LITRYN_FORMAT_LINK && !literal(m.kind));
    const bool lined = m.kind == LITRYN_FORMAT_UNDERLINE;
    bool fixed;
    size_t at;
    size_t added = 0;
    writes(t, &m, c->change->property, c->change->mark, &fixed, &at);
    if (fixed && writes_asked(c, &m, fixed, at))
    {
        *out = id;
        return LITRYN_OK;
    }
    litryn_format_option asked;
    litryn_format_option line;
    TRY(option_make(t, c->change->property, c->change->value, c->change->length, subject, &asked));
    size_t from = m.options;
    size_t count = m.option_count;
    if (subject && at == NONE && count && litryn_format_option_at(t, from)->subject)
    {
        ++from; /* A block's own style, which no text's is: the new one stands in its place. */
        --count;
    }
    TRY(litryn_vector_reserve(&t->options, t->options.length + count + 2));
    m.options = t->options.length;
    if (subject && at == NONE)
    {
        TRY(litryn_vector_append(&t->options, &asked, 1));
        ++added;
    }
    if (lined && !fixed)
    {
        /* \\underline{…} with another option is \\format(underline: true, …){…}. */
        TRY(option_make(t, "underline", "true", 4, false, &line));
        TRY(litryn_vector_append(&t->options, &line, 1));
        ++added;
    }
    for (size_t i = from; i < from + count; ++i)
    {
        litryn_format_option o = *litryn_format_option_at(t, i);
        o.value = i == at ? asked.value : o.value;
        o.value_length = i == at ? asked.value_length : o.value_length;
        TRY(litryn_vector_append(&t->options, &o, 1));
    }
    if (!subject && at == NONE)
    {
        TRY(litryn_vector_append(&t->options, &asked, 1));
        ++added;
    }
    m.option_count = count + added;
    m.kind = lined || m.kind == LITRYN_FORMAT_COLOR ? LITRYN_FORMAT_FORMAT : m.kind;
    m.written = false;
    m.restyled |= c->style;
    m.change = c->serial;
    TRY(command_shorten(t, &m));
    return command_put(c, m, out);
}

/* The command that writes the change alone, round text or, `block`, round paragraphs. */
static litryn_result command_made(format_changer *c, bool block, size_t *out)
{
    litryn_format_command m = {.scope = NONE,
                               .kind = puts_command(c->change) ? c->change->mark
                                       : block                 ? LITRYN_FORMAT_BLOCK
                                                               : LITRYN_FORMAT_FORMAT,
                               .options = c->t->options.length,
                               .change = c->serial};
    if (!is_mark(m.kind))
    {
        litryn_format_option o;
        TRY(option_make(c->t, c->change->property, c->change->value, c->change->length,
                        c->style || c->link, &o));
        TRY(litryn_vector_append(&c->t->options, &o, 1));
        m.option_count = 1;
        m.restyled = c->style;
        TRY(command_shorten(c->t, &m));
    }
    return command_put(c, m, out);
}

/* What text shows --------------------------------------------------------------------------- */

static litryn_format_answer opposite(litryn_format_answer a)
{
    return a == LITRYN_FORMAT_YES  ? LITRYN_FORMAT_NO
           : a == LITRYN_FORMAT_NO ? LITRYN_FORMAT_YES
                                   : a;
}

/* Whether text in the commands `path` shows what is asked: as the source stands down to the first
 * that is not as it was, and from there by what each sets. */
static litryn_format_answer path_shows(const format_changer *c, const size_t *path, size_t count)
{
    const litryn_format_text *const t = c->t;
    litryn_format_answer shown = !c->written                   ? t->base
                                 : c->script && !c->change->on ? LITRYN_FORMAT_YES
                                                               : LITRYN_FORMAT_NO;
    bool same = !c->written;
    size_t round = NONE;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_format_command *const m = litryn_format_command_at(t, path[k]);
        const bool scoped = m->scope != NONE;
        const litryn_format_scope *const s = scoped ? litryn_format_scope_at(t, m->scope) : NULL;
        const bool as_was = scoped && m->change != c->serial && !m->restyled && !c->written;
        litryn_format_answer given;
        bool fixed, moves;
        size_t at;
        if (as_was && same && s->parent == round)
        {
            shown = s->fact.inside;
            round = m->scope;
            continue;
        }
        if (writes(t, m, c->change->property, c->change->mark, &fixed, &at))
        {
            const bool turns = fixed && m->kind == LITRYN_FORMAT_EMPHASIS && scoped;
            const bool asked = writes_asked(c, m, fixed, at);
            shown = turns              ? opposite(shown)
                    : asked            ? LITRYN_FORMAT_YES
                    : fixed || !as_was ? LITRYN_FORMAT_NO
                    : s->fact.relative ? LITRYN_FORMAT_UNKNOWN
                                       : s->fact.inside;
            same = false;
        }
        else if (command_gives(c, path[k], &given, &moves))
        {
            shown = moves ? LITRYN_FORMAT_UNKNOWN : given;
            same = false;
        }
    }
    return shown;
}

/* Whether a piece shows what is asked, with the commands round it now. */
static bool piece_shows(const format_changer *c, size_t at)
{
    const litryn_format_piece *const p = litryn_format_piece_at(c->t, at);
    const format_slice was = ((const format_slice *)c->old.data)[at];
    const bool as_was = was.at == p->path && was.count == p->path_count;
    return (!c->written && as_was && p->shown != LITRYN_FORMAT_UNKNOWN
                ? p->shown
                : path_shows(c, litryn_format_path_at(c->t, at), p->path_count)) ==
           LITRYN_FORMAT_YES;
}

/* Whether a command in a line gives its text the property by what stands round it: a \\verb's look,
 * a style's size in em. */
static bool command_goes(const format_changer *c, size_t id)
{
    const litryn_format_command *const m = litryn_format_command_at(c->t, id);
    litryn_format_answer answer;
    bool moves;
    return !litryn_format_command_blocks(c->t, m) && command_gives(c, id, &answer, &moves) &&
           (moves || m->kind == LITRYN_FORMAT_CODE);
}

/* Whether a piece stands in a \\verb that gives it the property. */
static bool piece_code(const format_changer *c, size_t at)
{
    const size_t *const path = litryn_format_path_at(c->t, at);
    for (size_t k = 0; k < litryn_format_piece_at(c->t, at)->path_count; ++k)
    {
        if (litryn_format_command_at(c->t, path[k])->kind == LITRYN_FORMAT_CODE &&
            command_goes(c, path[k]))
        {
            return true;
        }
    }
    return false;
}

/* Whether a piece is a blank between pieces of code: they are told what is asked, it nothing. */
static bool piece_passes(const format_changer *c, size_t at)
{
    return c->code && litryn_format_piece_at(c->t, at)->blank && !piece_code(c, at);
}

/* Whether a piece shows the property itself: no such command from `held` on holds it. */
static bool piece_plain(const format_changer *c, size_t at, size_t held)
{
    const size_t *const path = litryn_format_path_at(c->t, at);
    if (piece_passes(c, at))
    {
        return false;
    }
    for (size_t k = held; k < litryn_format_piece_at(c->t, at)->path_count; ++k)
    {
        if (command_goes(c, path[k]))
        {
            return false;
        }
    }
    return true;
}

/* Whether such a command gives a piece the property, and the text round it shows what is asked. */
static bool piece_follows(const format_changer *c, size_t at)
{
    const size_t *const path = litryn_format_path_at(c->t, at);
    for (size_t k = litryn_format_piece_at(c->t, at)->path_count; k; --k)
    {
        if (command_writes(c, path[k - 1]))
        {
            return false;
        }
        if (command_given(c, path[k - 1]))
        {
            return command_goes(c, path[k - 1]) && path_shows(c, path, k - 1) == LITRYN_FORMAT_YES;
        }
    }
    return false;
}

/* A run read ------------------------------------------------------------------------------- */

/* What becomes of a command of the source or of a former run: itself, until told otherwise. */
static format_fate *fate_of(format_changer *c, size_t id)
{
    format_fate *const f = (format_fate *)c->fates.data + id;
    if (f->stamp != c->stamp)
    {
        *f = (format_fate){.stamp = c->stamp, .count = 1, .becomes = {id, NONE}};
    }
    return f;
}

static void becomes(format_changer *c, size_t id, size_t other)
{
    format_fate *const f = fate_of(c, id);
    f->count = other != NONE;
    f->becomes[0] = other;
}

/* `made` written right inside what becomes of `id`. */
static void becomes_with(format_changer *c, size_t id, size_t made)
{
    format_fate *const f = fate_of(c, id);
    f->becomes[f->count++] = made;
}

/* Whole paragraphs with what stands in their lines beside their words. */
static void run_widen(const litryn_format_text *t, format_run *run)
{
    const litryn_format_piece *const p = t->pieces.data;
    while (run->first && p[run->first - 1].kind == LITRYN_FORMAT_CARRIED &&
           p[run->first - 1].paragraph == p[run->first].paragraph && !p[run->first - 1].apart)
    {
        --run->first;
    }
    while (run->last < t->pieces.length && p[run->last].kind == LITRYN_FORMAT_CARRIED &&
           p[run->last].paragraph == p[run->last - 1].paragraph && !p[run->last].apart)
    {
        ++run->last;
    }
}

/* Whether a command whose words are all the run's holds piece `at` beside them, an object at its
 * edge. */
static bool run_holds(format_changer *c, const format_run *run, size_t at)
{
    const size_t *const path = litryn_format_path_at(c->t, at);
    for (size_t k = run->held; k < litryn_format_piece_at(c->t, at)->path_count; ++k)
    {
        const format_fate *const f = fate_of(c, path[k]);
        if (f->words && f->words == litryn_format_command_at(c->t, path[k])->solid)
        {
            return true;
        }
    }
    return false;
}

/* The run's words counted, in it and in each command; the first of them *lead, *shared how many
 * commands all have round them, *shown whether they show what is asked, all or all but those that
 * go by others that do. */
static void run_count(format_changer *c, const format_run *run, size_t *lead, size_t *shared,
                      bool *shown)
{
    const litryn_format_text *const t = c->t;
    const litryn_format_piece *const pieces = t->pieces.data;
    *lead = *shared = 0;
    bool all = true, rest = true, plain = c->among;
    c->words = 0;
    c->several = false;
    for (size_t i = run->first; i < run->last; ++i)
    {
        const litryn_format_piece *const p = &pieces[i];
        if (!litryn_format_piece_takes(t, p, c->change))
        {
            continue;
        }
        const size_t *const path = litryn_format_path_at(t, i);
        *lead = c->words ? *lead : i;
        *shared = !c->words || p->path_count < *shared ? p->path_count : *shared;
        const size_t *const first = litryn_format_path_at(t, *lead);
        for (size_t k = 0; k < p->path_count; ++k)
        {
            *shared = k < *shared && path[k] != first[k] ? k : *shared;
            ++fate_of(c, path[k])->words;
        }
        c->several |= p->paragraph != pieces[*lead].paragraph || p->kind == LITRYN_FORMAT_LISTED;
        const bool shows = piece_passes(c, i) || piece_shows(c, i);
        all = all && shows;
        rest = rest && (shows || piece_follows(c, i));
        plain = plain || (shows && piece_plain(c, i, run->held));
        ++c->words;
    }
    *shown = all || (rest && plain);
}

/* Whether piece `at`, the run's last on one side, `beside` the one past it and `far` the run's last
 * on the other, stays out of the change: its words show what is asked, in a command that would be
 * parted there. */
static bool stays_beside(const format_changer *c, const format_run *run, size_t at, size_t beside,
                         size_t far)
{
    const litryn_format_text *const t = c->t;
    const litryn_format_piece *const p = litryn_format_piece_at(t, at);
    if (!litryn_format_piece_takes(t, p, c->change))
    {
        return true;
    }
    if (beside >= t->pieces.length || !piece_shows(c, at))
    {
        return false;
    }
    const size_t *const path = litryn_format_path_at(t, at);
    for (size_t k = run->held; k < p->path_count; ++k)
    {
        if (path_holds(t, beside, path[k]) && !path_holds(t, far, path[k]))
        {
            return true;
        }
    }
    return false;
}

static void run_trim(format_changer *c, format_run *run)
{
    const format_run whole = *run;
    const size_t before = run->first - 1;
    const size_t after = run->last;
    while (run->first < run->last && stays_beside(c, run, run->first, before, run->last - 1))
    {
        ++run->first;
    }
    while (run->first < run->last && stays_beside(c, run, run->last - 1, after, run->first))
    {
        --run->last;
    }
    for (size_t i = whole.first; i < whole.last && !c->among; ++i)
    {
        c->among = (i < run->first || i >= run->last) &&
                   litryn_format_piece_takes(c->t, litryn_format_piece_at(c->t, i), c->change) &&
                   piece_plain(c, i, run->held);
    }
}

/* Whether a \\block may be written in a command's text. */
static bool holds_blocks(const litryn_format_text *t, size_t id)
{
    const litryn_format_command *const m = litryn_format_command_at(t, id);
    return m->scope == NONE ? m->kind == LITRYN_FORMAT_BLOCK
                            : litryn_format_scope_at(t, m->scope)->blocks;
}

/* Whether the selected words of a run's paragraphs are pieces of code, which has the property by
 * its look or a style and keeps that beside other text. A blank alone between them is none. */
static bool run_codes(format_changer *c, const format_run *run)
{
    const litryn_format_text *const t = c->t;
    const litryn_format_piece *const p = t->pieces.data;
    if (run->first >= c->coded_from && run->last <= c->coded_until)
    {
        return c->coded;
    }
    size_t from = run->first;
    size_t until = run->last;
    while (from > t->first && p[from - 1].paragraph == p[run->first].paragraph)
    {
        --from;
    }
    while (until < t->last && p[until].paragraph == p[run->last - 1].paragraph)
    {
        ++until;
    }
    bool other = false;
    c->coded = false;
    for (size_t i = from; !other && i < until; ++i)
    {
        if (!p[i].blank && litryn_format_piece_takes(t, &p[i], c->change))
        {
            c->coded = piece_code(c, i);
            other = !c->coded;
        }
    }
    c->coded_from = from;
    c->coded_until = until;
    return c->coded;
}

/* The run read for its change, into the changer's lists. *shown, nothing is to be done. */
static litryn_result run_read(format_changer *c, format_run *run, bool *shown)
{
    litryn_format_text *const t = c->t;
    c->among = false;
    c->code = c->change->length && run_codes(c, run);
    if (!run->line)
    {
        run_widen(t, run);
    }
    else if (c->change->length)
    {
        run_trim(c, run);
    }
    const size_t fates = c->fates.length;
    const size_t commands = t->commands.length;
    TRY(litryn_vector_reserve(&c->fates, commands));
    if (commands > fates)
    {
        memset((format_fate *)c->fates.data + fates, 0, (commands - fates) * sizeof(format_fate));
        c->fates.length = commands;
    }
    ++c->stamp;
    size_t lead;
    size_t shared;
    run_count(c, run, &lead, &shared, shown);
    if (!c->words || (*shown && c->change->length))
    {
        *shown = true;
        return LITRYN_OK;
    }
    *shown = false;
    /* A block's words are formatted in it, and a command that holds other words too stays round
     * these; a document's own command has its text formatted, whatever it makes of it. */
    for (size_t k = run->held; k < shared; ++k)
    {
        const size_t id = litryn_format_path_at(t, lead)[k];
        const litryn_format_command *const m = litryn_format_command_at(t, id);
        const bool in = litryn_format_command_blocks(t, m)
                            ? m->kind != LITRYN_FORMAT_PART && (!c->several || holds_blocks(t, id))
                            : m->kind == LITRYN_FORMAT_CALL ||
                                  (m->solid != c->words && m->kind != LITRYN_FORMAT_CODE);
        run->held = in ? k + 1 : run->held;
    }
    while (run->first && run_holds(c, run, run->first - 1))
    {
        --run->first;
    }
    while (run->last < t->pieces.length && run_holds(c, run, run->last))
    {
        ++run->last;
    }
    c->outside.length = c->chain.length = c->inner.length = 0;
    for (size_t k = 0; k < shared; ++k)
    {
        const size_t id = litryn_format_path_at(t, lead)[k];
        const litryn_format_command *const m = litryn_format_command_at(t, id);
        const bool block = litryn_format_command_blocks(t, m);
        format_fate *const f = fate_of(c, id);
        f->shared = k >= run->held;
        f->round = k < run->held && block && m->solid == c->words;
        if (k < run->held || !block)
        {
            TRY(litryn_vector_append(k < run->held ? &c->outside : &c->chain, &id, 1));
        }
    }
    for (size_t i = run->first; i < run->last; ++i)
    {
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        const bool words = litryn_format_piece_takes(t, p, c->change);
        for (size_t k = run->held; k < p->path_count; ++k)
        {
            const size_t id = litryn_format_path_at(t, i)[k];
            format_fate *const f = fate_of(c, id);
            c->several |= words && litryn_format_command_blocks(t, litryn_format_command_at(t, id));
            TRY(f->listed ? LITRYN_OK : litryn_vector_append(&c->inner, &id, 1));
            f->listed = true;
        }
    }
    return LITRYN_OK;
}

/* A run changed ---------------------------------------------------------------------------- */

/* The commands round the run as they become. */
static litryn_result plain_make(format_changer *c)
{
    c->plain.length = 0;
    for (size_t k = 0; k < c->outside.length; ++k)
    {
        const format_fate *const f = fate_of(c, id_at(&c->outside, k));
        TRY(litryn_vector_append(&c->plain, f->becomes, f->count));
    }
    return LITRYN_OK;
}

/* Whether a command may be parted at the run's edges: a \\block between paragraphs. */
static bool parted_at(const format_changer *c, const format_run *run, size_t id)
{
    const litryn_format_command *const m = litryn_format_command_at(c->t, id);
    if (!litryn_format_command_blocks(c->t, m))
    {
        return !m->locked && !never_parted(m->kind) && m->kind != LITRYN_FORMAT_CODE;
    }
    bool own = !m->locked && m->kind == LITRYN_FORMAT_BLOCK &&
               !(m->scope != NONE && litryn_format_scope_at(c->t, m->scope)->held);
    for (size_t i = run->first; own && i < run->last; ++i)
    {
        own = ((const bool *)c->whole.data)[i] ||
              !litryn_format_piece_takes(c->t, litryn_format_piece_at(c->t, i), c->change);
    }
    return own;
}

/* The commands round the run from `k` on are parted at its edges: `made` in place of that one,
 * NONE for nothing, those inside it opened again but for what writes the property. */
static litryn_result plain_part(format_changer *c, size_t k, size_t made)
{
    size_t *const path = c->plain.data;
    size_t kept = k;
    if (made != NONE)
    {
        path[kept++] = made;
    }
    for (size_t j = k + 1; j < c->plain.length; ++j)
    {
        if (!command_writes(c, path[j]))
        {
            TRY(command_put(c, *litryn_format_command_at(c->t, path[j]), &path[kept]));
            ++kept;
        }
    }
    c->plain.length = kept;
    return LITRYN_OK;
}

/* The command round the run that, ended before it with all in it and those opened again after it
 * that do not write the property, leaves its words as asked, no other option written twice; NONE
 * for none. */
static litryn_result parting_find(format_changer *c, const format_run *run, size_t *out)
{
    const size_t *const path = c->plain.data;
    bool parts = true;
    *out = NONE;
    c->without.length = 0;
    TRY(litryn_vector_append(&c->without, path, c->plain.length));
    for (size_t k = c->plain.length; k-- > 0;)
    {
        size_t *const without = c->without.data;
        const litryn_format_kind kind = litryn_format_command_at(c->t, path[k])->kind;
        size_t rest = NONE;
        parts = parts && parted_at(c, run, path[k]);
        if (!command_writes(c, path[k]))
        {
            parts = parts && (c->script || is_mark(kind) || kind == LITRYN_FORMAT_UNDERLINE);
            continue;
        }
        if (parts && !c->script)
        {
            TRY(command_without(c, path[k], &rest));
        }
        if (!parts || rest != NONE)
        {
            return LITRYN_OK;
        }
        --c->without.length;
        memmove(without + k, without + k + 1, (c->without.length - k) * sizeof(*without));
        if (c->script || path_shows(c, without, c->without.length) == LITRYN_FORMAT_YES)
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The property taken from a command, unless a comment in its opening could go with that: *stays, it
 * is told what is asked instead, one that takes no options by a command round its words. With no
 * value asked it stays as it is only where the whole opening would go. */
static litryn_result command_rid(format_changer *c, size_t id, bool *stays)
{
    size_t rest;
    *stays = false;
    TRY(command_without(c, id, &rest));
    TRY(rest == NONE || c->change->length
            ? command_commented(c->t, litryn_format_command_at(c->t, id), stays)
            : LITRYN_OK);
    if (!*stays)
    {
        becomes(c, id, rest);
        return LITRYN_OK;
    }
    if (!c->change->length)
    {
        c->t->left = c->t->commented = true;
        return LITRYN_OK;
    }
    const litryn_format_kind kind = litryn_format_command_at(c->t, id)->kind;
    const bool inside = kind == LITRYN_FORMAT_COLOR || litryn_format_mark_of(kind).opening;
    TRY(inside ? command_made(c, false, &rest) : command_with(c, id, &rest));
    if (inside)
    {
        becomes_with(c, id, rest);
    }
    else
    {
        becomes(c, id, rest);
    }
    fate_of(c, id)->beyond = true;
    return LITRYN_OK;
}

/* The property taken away: from every command among the words, or of a block that holds just them,
 * that writes it, else from the nearest round them, which is parted. *done, nothing is to be. */
static litryn_result run_clear(format_changer *c, const format_run *run, bool *done)
{
    const litryn_vector *const lists[] = {&c->inner, &c->outside};
    bool own = false;
    for (size_t l = 0; l < 2; ++l)
    {
        for (size_t i = 0; i < lists[l]->length; ++i)
        {
            const size_t id = id_at(lists[l], i);
            if (command_writes(c, id) && (!l || fate_of(c, id)->round))
            {
                bool stays;
                TRY(command_rid(c, id, &stays));
                own = true;
            }
        }
    }
    TRY(plain_make(c));
    if (own)
    {
        return LITRYN_OK;
    }
    size_t k = c->plain.length;
    size_t rest;
    while (k && !command_writes(c, id_at(&c->plain, k - 1)))
    {
        --k;
    }
    *done = !k;
    for (size_t j = k ? k - 1 : 0; !*done && j < c->plain.length; ++j)
    {
        *done = !parted_at(c, run, id_at(&c->plain, j));
        c->t->left |= *done;
    }
    if (*done)
    {
        return LITRYN_OK;
    }
    TRY(command_without(c, id_at(&c->plain, k - 1), &rest));
    return plain_part(c, k - 1, rest);
}

/* Which of a run's commands the property may be written in. */
typedef struct format_places
{
    size_t given; /* The innermost of the chain that gives it, an index of the chain; */
    size_t part;  /* a list or a table that writes it and holds just the words; */
    size_t owner; /* the innermost block that does, */
    size_t block; /* and the innermost \\block that holds just them, where no command nearer them
                   * writes or gives it. */
    bool told;    /* One that holds just the words keeps the property, told what is asked. */
} format_places;

/* The property taken from what writes it among the words and just round them, and where it may be
 * written instead. */
static litryn_result places_find(format_changer *c, format_places *out)
{
    *out = (format_places){NONE, NONE, NONE, NONE, false};
    for (size_t j = 0; j < c->chain.length; ++j)
    {
        const size_t id = id_at(&c->chain, j);
        litryn_format_answer given;
        bool moves;
        const bool gives = command_gives(c, id, &given, &moves);
        out->given = gives && !(c->among && command_goes(c, id)) ? j : out->given;
    }
    for (size_t i = 0; i < c->inner.length; ++i)
    {
        const size_t id = id_at(&c->inner, i);
        const litryn_format_kind kind = litryn_format_command_at(c->t, id)->kind;
        bool stays;
        if (!command_writes(c, id))
        {
            continue;
        }
        format_fate *const f = fate_of(c, id);
        out->part = f->shared && kind == LITRYN_FORMAT_PART ? id : out->part;
        f->kept =
            command_given(c, id) &&
            !(f->shared && !litryn_format_command_blocks(c->t, litryn_format_command_at(c->t, id)));
        TRY(command_rid(c, id, &stays));
        for (size_t j = out->given == NONE ? 0 : out->given; stays && j < c->chain.length; ++j)
        {
            out->told = out->told || id_at(&c->chain, j) == id;
        }
    }
    for (size_t k = 0; k < c->outside.length; ++k)
    {
        const size_t id = id_at(&c->outside, k);
        const bool round = fate_of(c, id)->round;
        const bool own = command_writes(c, id);
        if (command_given(c, id) || (own && !round))
        {
            out->owner = out->block = NONE;
            out->told = false;
        }
        if (round && litryn_format_command_at(c->t, id)->kind == LITRYN_FORMAT_BLOCK)
        {
            out->block = id;
        }
        if (round && own)
        {
            bool stays;
            out->owner = id;
            TRY(command_rid(c, id, &stays));
            out->told = out->told || (stays && out->given == NONE);
        }
    }
    return plain_make(c);
}

/* The property written where the words take it: *wrapper a command of its own round them all,
 * NONE where it stands in another. */
static litryn_result run_write(format_changer *c, const format_places *places, size_t *wrapper)
{
    const bool own = puts_command(c->change); /* A command of its own, no option of another's. */
    const bool given = places->given != NONE;
    const size_t last = c->outside.length ? id_at(&c->outside, c->outside.length - 1) : NONE;
    size_t in = NONE;
    size_t format = NONE;
    size_t shorter = NONE;
    size_t marked = given ? places->given : NONE;
    for (size_t j = given ? places->given : 0; j < c->chain.length; ++j)
    {
        const size_t id = id_at(&c->chain, j);
        const litryn_format_command *const m = litryn_format_command_at(c->t, id);
        const bool options = !m->locked && takes_options(m->kind);
        const bool small =
            !m->locked && (m->kind == LITRYN_FORMAT_COLOR || m->kind == LITRYN_FORMAT_UNDERLINE);
        in = (options || small) && command_writes(c, id) ? id : in;
        format = options && m->kind == LITRYN_FORMAT_FORMAT ? id : format;
        shorter = small ? id : shorter;
        marked = is_mark(m->kind) ? j : marked;
    }
    const size_t giver = given ? id_at(&c->chain, places->given) : last;
    const litryn_format_command *const m =
        giver != NONE ? litryn_format_command_at(c->t, giver) : NULL;
    if (in == NONE && !c->link && m && literal(m->kind))
    {
        if (m->locked)
        {
            c->t->left = true;
            return LITRYN_OK;
        }
        in = giver;
    }
    if (in == NONE && !given)
    {
        in = places->part != NONE ? places->part : places->owner;
    }
    if (in == NONE && !own)
    {
        in = format != NONE                                  ? format
             : shorter != NONE                               ? shorter
             : given && !m->locked && takes_options(m->kind) ? giver
             : !given && !c->style                           ? places->block
                                                             : NONE;
    }
    if (in != NONE)
    {
        size_t with;
        TRY(command_with(c, in, &with));
        becomes(c, in, with);
        return plain_make(c);
    }
    TRY(command_made(c, c->several, wrapper));
    const size_t inside = own ? places->given : c->several ? NONE : marked;
    if (inside != NONE)
    {
        becomes_with(c, id_at(&c->chain, inside), *wrapper);
        *wrapper = NONE;
    }
    return LITRYN_OK;
}

/* The property given its value. *done, the run stays as it is. */
static litryn_result run_set(format_changer *c, const format_run *run, size_t *wrapper, bool *done)
{
    format_places places;
    TRY(places_find(c, &places));
    if (places.told || (c->code && places.given == NONE))
    {
        return LITRYN_OK; /* Pieces of code are each told. */
    }
    litryn_format_answer under;
    bool moves = false;
    if (places.given != NONE)
    {
        command_gives(c, id_at(&c->chain, places.given), &under, &moves);
    }
    else
    {
        under = path_shows(c, c->plain.data, c->plain.length);
    }
    if (under == LITRYN_FORMAT_YES && !moves)
    {
        return LITRYN_OK;
    }
    if (places.given == NONE)
    {
        size_t at;
        size_t made = NONE;
        TRY(parting_find(c, run, &at));
        if (at != NONE)
        {
            /* A script stands in no other: the new one takes its place round these words. */
            TRY(c->script && c->change->on ? command_made(c, false, &made) : LITRYN_OK);
            return plain_part(c, at, made);
        }
    }
    if (c->script && !c->change->on)
    {
        *done = c->t->left = true; /* No command takes a script off. */
        return LITRYN_OK;
    }
    return run_write(c, &places, wrapper);
}

/* What stands among the words and gives itself the property is told it too, a block in its own
 * text afterwards. The run needs no `wrapper` where that tells every word. */
static litryn_result run_tell(format_changer *c, const format_run *run, size_t *wrapper)
{
    const litryn_format_text *const t = c->t;
    bool plain = c->among;
    for (size_t i = run->first; !plain && i < run->last; ++i)
    {
        plain = litryn_format_piece_takes(t, litryn_format_piece_at(t, i), c->change) &&
                piece_plain(c, i, run->held);
    }
    for (size_t i = 0; i < c->inner.length; ++i)
    {
        const size_t id = id_at(&c->inner, i);
        const litryn_format_command m = *litryn_format_command_at(t, id);
        const bool block = litryn_format_command_blocks(t, &m);
        const bool options =
            literal(m.kind) || (!m.locked && takes_options(m.kind) && !puts_command(c->change));
        format_fate *const f = fate_of(c, id);
        litryn_format_answer given;
        bool moves;
        size_t told;
        if (!m.picked || (f->shared && !block) || !command_gives(c, id, &given, &moves))
        {
            continue; /* An object alone in a command shows nothing of it. */
        }
        if (m.locked && literal(m.kind))
        {
            c->t->left = f->beyond = true;
            continue;
        }
        const bool as_asked = given == LITRYN_FORMAT_YES && !moves;
        if (f->kept || m.kind == LITRYN_FORMAT_LISTING)
        {
            if (!as_asked)
            {
                TRY(command_with(c, id, &told));
                becomes(c, id, told);
                f->beyond = true;
            }
            continue;
        }
        if (!block && (as_asked || (plain && command_goes(c, id))))
        {
            continue; /* It shows that, or what follows from the words beside it that do. */
        }
        f->beyond = true;
        if (!block)
        {
            TRY(options ? command_with(c, id, &told) : command_made(c, false, &told));
            if (options)
            {
                becomes(c, id, told);
            }
            else
            {
                becomes_with(c, id, told);
            }
        }
    }
    bool all = true;
    for (size_t i = run->first; all && i < run->last; ++i)
    {
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        bool told = !litryn_format_piece_takes(t, p, c->change) || piece_passes(c, i);
        for (size_t k = run->held; !told && k < p->path_count; ++k)
        {
            told = fate_of(c, litryn_format_path_at(t, i)[k])->beyond;
        }
        all = told;
    }
    *wrapper = all ? NONE : *wrapper;
    return LITRYN_OK;
}

/* Piece `at` given `outside` and what its commands from `held` on become. */
static litryn_result piece_place(format_changer *c, size_t at, const litryn_vector *outside,
                                 size_t held)
{
    litryn_format_text *const t = c->t;
    const size_t start = t->paths.length;
    const size_t count = litryn_format_piece_at(t, at)->path_count;
    const size_t round = outside ? outside->length : 0;
    TRY(litryn_vector_reserve(&t->paths, start + round + 2 * (count - held)));
    TRY(round ? litryn_vector_append(&t->paths, outside->data, round) : LITRYN_OK);
    for (size_t k = held; k < count; ++k)
    {
        const format_fate *const f = fate_of(c, litryn_format_path_at(t, at)[k]);
        TRY(litryn_vector_append(&t->paths, f->becomes, f->count));
    }
    path_set(c, at, start);
    return LITRYN_OK;
}

/* The run's commands as they become, and those of what a block holds beside just its words. */
static litryn_result run_place(format_changer *c, const format_run *run)
{
    for (size_t i = run->first; i < run->last; ++i)
    {
        TRY(piece_place(c, i, &c->plain, run->held));
    }
    for (size_t k = 0; k < c->outside.length; ++k)
    {
        const size_t id = id_at(&c->outside, k);
        if (!fate_of(c, id)->round)
        {
            continue;
        }
        const litryn_format_command m = *litryn_format_command_at(c->t, id);
        for (size_t i = m.first; i < m.last; ++i)
        {
            const bool beside = i < run->first || i >= run->last;
            TRY(beside && path_holds(c->t, i, id) ? piece_place(c, i, NULL, 0) : LITRYN_OK);
        }
        break; /* The others stand in this one. */
    }
    return LITRYN_OK;
}

/* The paragraphs of the blocks among the words that give their text the property: each is changed
 * in its own line, where it does not show what is asked now. */
static litryn_result runs_later(format_changer *c, const format_run *run)
{
    const litryn_format_text *const t = c->t;
    for (size_t l = 0; l < c->inner.length; ++l)
    {
        const size_t id = id_at(&c->inner, l);
        const litryn_format_command m = *litryn_format_command_at(t, id);
        const format_fate *const f = fate_of(c, id);
        if (!f->beyond || f->kept || m.kind == LITRYN_FORMAT_LISTING ||
            !litryn_format_command_blocks(t, &m))
        {
            continue;
        }
        const size_t from = m.first > run->first ? m.first : run->first;
        const size_t until = m.last < run->last ? m.last : run->last;
        for (size_t i = from, next; i < until; i = next)
        {
            const size_t paragraph = litryn_format_piece_at(t, i)->paragraph;
            for (next = i + 1;
                 next < until && litryn_format_piece_at(t, next)->paragraph == paragraph; ++next)
            {
            }
            if (path_holds(t, i, id))
            {
                format_run later = {.first = i, .last = next, .line = true};
                while (litryn_format_path_at(t, i)[later.held++] != id)
                {
                }
                TRY(litryn_vector_append(&c->runs, &later, 1));
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result run_change(format_changer *c, size_t at)
{
    format_run run = ((const format_run *)c->runs.data)[at];
    size_t wrapper = NONE;
    bool done;
    TRY(run_read(c, &run, &done));
    if (done)
    {
        return LITRYN_OK;
    }
    TRY(c->change->length ? run_set(c, &run, &wrapper, &done) : run_clear(c, &run, &done));
    if (done)
    {
        return LITRYN_OK;
    }
    if (c->change->length)
    {
        TRY(run_tell(c, &run, &wrapper));
    }
    TRY(wrapper == NONE ? LITRYN_OK : litryn_vector_append(&c->plain, &wrapper, 1));
    TRY(run_place(c, &run));
    return runs_later(c, &run);
}

/* The runs --------------------------------------------------------------------------------- */

/* Whether the selection holds every word of a command that stands by itself. */
static bool selected_whole(const litryn_format_text *t, const litryn_format_command *m)
{
    return m->solid == m->picked &&
           (m->scope == NONE || !litryn_format_scope_at(t, m->scope)->held);
}

/* How many of a piece's commands stay round it as they are: down to the last that holds trouble
 * the selection does too, or that it does not hold whole and that is never parted; `line`, down to
 * its block. */
static size_t held_of(const format_changer *c, size_t at, bool line)
{
    const litryn_format_text *const t = c->t;
    const size_t *const path = litryn_format_path_at(t, at);
    const size_t count = litryn_format_piece_at(t, at)->path_count;
    size_t held = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_format_command *const m = litryn_format_command_at(t, path[k]);
        const bool all = selected_whole(t, m);
        const bool stays =
            litryn_format_command_blocks(t, m) ? line || !all : never_parted(m->kind) && !all;
        held = m->troubled || stays ? k + 1 : held;
    }
    while (held && held < count &&
           litryn_format_command_at(t, path[held - 1])->kind == LITRYN_FORMAT_PART &&
           litryn_format_command_blocks(t, litryn_format_command_at(t, path[held])))
    {
        ++held;
    }
    return held;
}

/* Whether a block round a piece writes the property and all it holds is selected: it is changed
 * there. */
static bool block_writes(const format_changer *c, size_t at)
{
    const litryn_format_text *const t = c->t;
    const size_t *const path = litryn_format_path_at(t, at);
    for (size_t k = 0; k < litryn_format_piece_at(t, at)->path_count; ++k)
    {
        const litryn_format_command *const m = litryn_format_command_at(t, path[k]);
        if (litryn_format_command_blocks(t, m) && selected_whole(t, m) &&
            command_writes(c, path[k]))
        {
            return true;
        }
    }
    return false;
}

/* Whether piece `at` goes on the run that ends before it. */
static bool run_goes_on(const format_changer *c, const format_run *run, size_t at, size_t held,
                        bool line)
{
    const litryn_format_piece *const p = c->t->pieces.data;
    const size_t *const here = litryn_format_path_at(c->t, at);
    const size_t *const there = litryn_format_path_at(c->t, run->last - 1);
    if (run->line != line || run->held != held ||
        (line && p[run->last - 1].paragraph != p[at].paragraph))
    {
        return false;
    }
    for (size_t k = 0; k < held; ++k)
    {
        if (here[k] != there[k])
        {
            return false;
        }
    }
    for (size_t i = run->last; i < at; ++i)
    {
        if (p[i].kind == LITRYN_FORMAT_TROUBLE || p[i].apart)
        {
            return false;
        }
    }
    return true;
}

static litryn_result runs_find(format_changer *c)
{
    const litryn_format_text *const t = c->t;
    for (size_t i = c->first; i < c->last; ++i)
    {
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        if (!litryn_format_piece_takes(t, p, c->change))
        {
            continue;
        }
        /* What writes its own words takes no mark, and loses one round it by a \\block. */
        const bool ends = p->kind == LITRYN_FORMAT_LISTED && !c->change->on;
        const bool blocks =
            c->change->paragraphs || !c->change->length || ends || block_writes(c, i);
        bool line = !((const bool *)c->whole.data)[i] || !blocks;
        size_t held = held_of(c, i, line);
        if (!line && held && !holds_blocks(t, litryn_format_path_at(t, i)[held - 1]))
        {
            line = true;
            held = held_of(c, i, line);
        }
        if (line && p->kind == LITRYN_FORMAT_LISTED)
        {
            continue; /* No command of a line holds it. */
        }
        format_run *const last =
            c->runs.length ? (format_run *)c->runs.data + c->runs.length - 1 : NULL;
        if (last && run_goes_on(c, last, i, held, line))
        {
            last->last = i + 1;
            continue;
        }
        const format_run run = {.first = i, .last = i + 1, .held = held, .line = line};
        TRY(litryn_vector_append(&c->runs, &run, 1));
    }
    return LITRYN_OK;
}

/* Neighbours made equal -------------------------------------------------------------------- */

/* Whether only spaces and line endings, or, `line`, comments, stand in [from, until). */
static litryn_result gap_blank(const litryn_format_text *t, size_t from, size_t until, bool line,
                               bool *out)
{
    *out = true;
    for (size_t at = from, next; *out && at < until; at = next)
    {
        unsigned char byte;
        next = at + 1;
        TRY(litryn_source_copy(t->request.source, t->request.revision, at, 1, &byte));
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            TRY(line ? litryn_format_comment_end(t, at, &next) : LITRYN_OK);
            *out = line && next > at;
        }
    }
    return LITRYN_OK;
}

size_t litryn_format_scopes_common(const litryn_format_text *t, size_t a, size_t b)
{
    /* A command is read after the one round it, so the later of two holds not the other. */
    while (a != b)
    {
        if (b == NONE || (a != NONE && a > b))
        {
            a = litryn_format_scope_at(t, a)->parent;
        }
        else
        {
            b = litryn_format_scope_at(t, b)->parent;
        }
    }
    return a;
}

/* Whether nothing stands between piece `at` and the one before it beside the commands that end and
 * start there: no empty command, and between paragraphs no comment. */
static litryn_result gap_clear(const litryn_format_text *t, size_t at, bool *out)
{
    const litryn_format_piece *const p = litryn_format_piece_at(t, at);
    const litryn_format_piece *const before = p - 1;
    const size_t common = litryn_format_scopes_common(t, before->scope, p->scope);
    const bool line = before->paragraph == p->paragraph;
    size_t from = before->end;
    size_t until = p->start;
    *out = false;
    for (size_t s = before->scope; s != common; s = litryn_format_scope_at(t, s)->parent)
    {
        const litryn_format_scope *const scope = litryn_format_scope_at(t, s);
        TRY(gap_blank(t, from, scope->close, line, out));
        if (!*out)
        {
            return LITRYN_OK;
        }
        from = scope->end;
    }
    for (size_t s = p->scope; s != common; s = litryn_format_scope_at(t, s)->parent)
    {
        const litryn_format_scope *const scope = litryn_format_scope_at(t, s);
        TRY(gap_blank(t, scope->open_end, until, line, out));
        if (!*out)
        {
            return LITRYN_OK;
        }
        until = scope->start;
    }
    return gap_blank(t, from, until, line, out);
}

/* Whether two commands write the same, their options in any order. */
static bool commands_equal(const litryn_format_text *t, const litryn_format_command *x,
                           const litryn_format_command *y)
{
    if (x->kind != y->kind || x->option_count != y->option_count || x->locked || y->locked)
    {
        return false;
    }
    for (size_t i = 0; i < x->option_count; ++i)
    {
        const litryn_format_option *const o = litryn_format_option_at(t, x->options + i);
        bool found = false;
        for (size_t j = 0; !found && j < y->option_count; ++j)
        {
            const litryn_format_option *const q = litryn_format_option_at(t, y->options + j);
            found = o->subject == q->subject &&
                    same_bytes(t, o->name, o->name_length, litryn_format_bytes_at(t, q->name),
                               q->name_length) &&
                    same_bytes(t, o->value, o->value_length, litryn_format_bytes_at(t, q->value),
                               q->value_length);
        }
        if (!found)
        {
            return false;
        }
    }
    return true;
}

/* Whether two \\verbs with the same options read as one with the text of both: their delimiters
 * alike, `{` or `[`, any `=` and `[`, and no closer made where their texts meet. */
static litryn_result code_joins(const litryn_format_text *t, const litryn_format_command *x,
                                const litryn_format_command *y, bool *out)
{
    *out = false;
    if (x->scope == NONE || y->scope == NONE)
    {
        return LITRYN_OK;
    }
    const litryn_format_scope *const a = litryn_format_scope_at(t, x->scope);
    const litryn_format_scope *const b = litryn_format_scope_at(t, y->scope);
    unsigned char left = 0;
    unsigned char right;
    for (size_t i = 1, brackets = 0; left != '{' && brackets < 2; ++i)
    {
        if (i > a->open_end - a->start || i > b->open_end - b->start)
        {
            return LITRYN_OK;
        }
        TRY(litryn_source_copy(t->request.source, t->request.revision, a->open_end - i, 1, &left));
        TRY(litryn_source_copy(t->request.source, t->request.revision, b->open_end - i, 1, &right));
        if (left != right)
        {
            return LITRYN_OK;
        }
        brackets += left == '[';
    }
    const bool braces = left == '{';
    TRY(litryn_source_copy(t->request.source, t->request.revision, a->close - 1, 1, &left));
    *out = braces || (left != ']' && left != '=');
    return LITRYN_OK;
}

/* Whether the commands `x` and `y`, equally deep round piece `from` and round piece `at`, with
 * nothing between these but what goes with both, end up as one: this change made or changed one of
 * them, or brought them together. */
static litryn_result commands_join(const format_changer *c, size_t from, size_t at, size_t x,
                                   size_t y, bool *out)
{
    const litryn_format_text *const t = c->t;
    const litryn_format_piece *const p = litryn_format_piece_at(t, at);
    const litryn_format_piece *const before = litryn_format_piece_at(t, from);
    const litryn_format_command *const m = litryn_format_command_at(t, x);
    const litryn_format_command *const n = litryn_format_command_at(t, y);
    const bool line = before->paragraph == p->paragraph;
    *out = false;
    if (!m->solid || !n->solid || !commands_equal(t, m, n) || never_parted(m->kind) ||
        (litryn_format_command_blocks(t, m) ? m->kind != LITRYN_FORMAT_BLOCK : !line))
    {
        return LITRYN_OK;
    }
    /* Two that stood beside each other already are the source's own. */
    const format_slice *const old = c->old.data;
    const size_t *const paths = t->paths.data;
    const size_t *const left = paths + old[from].at;
    const size_t *const right = paths + old[at].at;
    size_t k = 0;
    while (k < old[from].count && k < old[at].count && left[k] == right[k])
    {
        ++k;
    }
    if (k < old[from].count && k < old[at].count && left[k] == x && right[k] == y)
    {
        return LITRYN_OK;
    }
    *out = m->kind != LITRYN_FORMAT_CODE || at == from + 1;
    TRY(*out && m->kind == LITRYN_FORMAT_CODE ? code_joins(t, m, n, out) : LITRYN_OK);
    for (size_t i = from + 1; *out && i <= at; ++i)
    {
        TRY(gap_clear(t, i, out));
    }
    return LITRYN_OK;
}

/* Whether a piece shows nothing of the change itself and goes with words beside it. */
static bool goes_with(const format_changer *c, size_t at)
{
    const litryn_format_piece *const p = litryn_format_piece_at(c->t, at);
    return p->kind == LITRYN_FORMAT_CARRIED && !litryn_format_piece_takes(c->t, p, c->change);
}

/* Whether piece `at` goes with the words of its line, which has some. */
static bool carried(const format_changer *c, size_t at)
{
    const litryn_format_piece *const pieces = c->t->pieces.data;
    const size_t count = c->t->pieces.length;
    size_t from = at;
    size_t until = at + 1;
    if (!goes_with(c, at) || pieces[at].apart)
    {
        return false;
    }
    while (from && goes_with(c, from) && pieces[from - 1].paragraph == pieces[at].paragraph)
    {
        --from;
    }
    while (until < count && goes_with(c, until) && pieces[until].paragraph == pieces[at].paragraph)
    {
        ++until;
    }
    return !goes_with(c, from) ||
           (until < count && pieces[until].paragraph == pieces[at].paragraph);
}

/* Piece `at` with `kept` in place of its command `gone`. */
static litryn_result path_rename(format_changer *c, size_t at, size_t gone, size_t kept)
{
    litryn_format_text *const t = c->t;
    const size_t start = t->paths.length;
    const size_t count = litryn_format_piece_at(t, at)->path_count;
    TRY(litryn_vector_reserve(&t->paths, start + count));
    for (size_t k = 0; k < count; ++k)
    {
        const size_t id = litryn_format_path_at(t, at)[k];
        TRY(litryn_vector_append(&t->paths, id == gone ? &kept : &id, 1));
    }
    path_set(c, at, start);
    return LITRYN_OK;
}

/* Neighbours this change left equal are one command. */
static litryn_result neighbours_join(format_changer *c)
{
    litryn_format_text *const t = c->t;
    size_t last = c->last;
    while (last < t->pieces.length && carried(c, last))
    {
        ++last;
    }
    for (size_t i = c->first ? c->first : 1; i <= last && i < t->pieces.length; ++i)
    {
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        size_t from = i - 1;
        while (from && carried(c, from) &&
               litryn_format_piece_at(t, from)->paragraph == p->paragraph)
        {
            --from;
        }
        const litryn_format_piece *const before = litryn_format_piece_at(t, from);
        if (p->kind == LITRYN_FORMAT_TROUBLE || before->kind == LITRYN_FORMAT_TROUBLE ||
            carried(c, i))
        {
            continue;
        }
        for (size_t k = 0; k < p->path_count && k < before->path_count; ++k)
        {
            const size_t x = litryn_format_path_at(t, from)[k];
            const size_t y = litryn_format_path_at(t, i)[k];
            bool join = false;
            if (x == y)
            {
                continue;
            }
            /* The one whose bytes stay is kept, and one with a comment never goes. */
            const bool first =
                litryn_format_command_at(t, x)->written || !litryn_format_command_at(t, y)->written;
            const size_t kept = first ? x : y;
            const size_t gone = first ? y : x;
            bool comment = false;
            TRY(commands_join(c, from, i, x, y, &join));
            TRY(join ? command_commented(t, litryn_format_command_at(t, gone), &comment)
                     : LITRYN_OK);
            if (!join || comment)
            {
                break;
            }
            const litryn_format_command m = *litryn_format_command_at(t, gone);
            for (size_t j = m.first; j < m.last; ++j)
            {
                if (path_holds(t, j, gone))
                {
                    TRY(path_rename(c, j, gone, kept));
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Whether piece `at` stood in command `id`, or in the one written in the source it stands for,
 * before this change. */
static bool stood_in(const format_changer *c, size_t at, size_t id)
{
    const format_slice slice = ((const format_slice *)c->old.data)[at];
    const size_t *const path = (const size_t *)c->t->paths.data + slice.at;
    const size_t scope = litryn_format_command_at(c->t, id)->scope;
    for (size_t k = 0; k < slice.count; ++k)
    {
        if (path[k] == id ||
            (scope != NONE && litryn_format_command_at(c->t, path[k])->scope == scope))
        {
            return true;
        }
    }
    return false;
}

/* How many commands from the outermost in go on from one piece to another, NONE for none. */
static size_t paths_shared(const litryn_format_text *t, size_t a, size_t b)
{
    size_t shared = 0;
    while (a != NONE && b != NONE && shared < litryn_format_piece_at(t, a)->path_count &&
           shared < litryn_format_piece_at(t, b)->path_count &&
           litryn_format_path_at(t, a)[shared] == litryn_format_path_at(t, b)[shared])
    {
        ++shared;
    }
    return shared;
}

/* Whether the command round piece `at` as its `k`th is one of the line that this change has start
 * or end there. */
static bool edge_made(const format_changer *c, size_t at, const size_t sides[2], size_t k)
{
    const size_t id = litryn_format_path_at(c->t, at)[k];
    bool same = stood_in(c, at, id);
    for (size_t i = 0; i < 2; ++i)
    {
        same = same && (sides[i] == NONE ||
                        stood_in(c, sides[i], id) == (k < paths_shared(c->t, at, sides[i])));
    }
    return !same && !litryn_format_command_blocks(c->t, litryn_format_command_at(c->t, id));
}

/* The pieces [first, last) go with the words on both their sides: each stands in the commands they
 * share, and in one that starts or ends there only where it did. */
static litryn_result carried_place(format_changer *c, size_t first, size_t last)
{
    litryn_format_text *const t = c->t;
    const size_t sides[2] = {first ? first - 1 : NONE, last < t->pieces.length ? last : NONE};
    const size_t shared = paths_shared(t, sides[0], sides[1]);
    for (size_t i = first; i < last; ++i)
    {
        const litryn_format_piece p = *litryn_format_piece_at(t, i);
        size_t kept = p.path_count;
        while (kept > shared && edge_made(c, i, sides, kept - 1))
        {
            --kept;
        }
        const size_t from =
            kept > shared || !shared ? p.path : litryn_format_piece_at(t, first - 1)->path;
        kept = kept > shared ? kept : shared;
        const size_t *const paths = t->paths.data;
        if (kept == p.path_count && !memcmp(paths + from, paths + p.path, kept * sizeof(*paths)))
        {
            continue;
        }
        const size_t start = t->paths.length;
        for (size_t k = 0; k < kept; ++k)
        {
            const size_t id = ((const size_t *)t->paths.data)[from + k];
            TRY(litryn_vector_append(&t->paths, &id, 1));
        }
        path_set(c, i, start);
    }
    return LITRYN_OK;
}

/* What stands carried beside changed words. */
static litryn_result carried_settle(format_changer *c)
{
    const litryn_format_text *const t = c->t;
    const size_t last = c->last;
    size_t i = c->first ? c->first - 1 : 0;
    while (i && carried(c, i))
    {
        --i;
    }
    for (size_t next; i <= last && i < t->pieces.length; i = next)
    {
        for (next = i; next < t->pieces.length && carried(c, next); ++next)
        {
        }
        TRY(next > i ? carried_place(c, i, next) : LITRYN_OK);
        next += next == i;
    }
    return LITRYN_OK;
}

/* A change --------------------------------------------------------------------------------- */

/* The links a change of one is of, those the selected text or a caret stands in, and all they
 * hold, which is changed with them. */
static void links_reach(format_changer *c)
{
    litryn_format_text *const t = c->t;
    const bool caret = t->first == t->last;
    size_t round = caret ? litryn_format_scope_holding(t, t->request.start) : NONE;
    for (; round != NONE; round = litryn_format_scope_at(t, round)->parent)
    {
        litryn_format_command *const m = litryn_format_command_at(t, round);
        m->reached = m->kind == LITRYN_FORMAT_LINK;
    }
    for (size_t i = t->first; i < t->last; ++i)
    {
        const size_t *const path = litryn_format_path_at(t, i);
        const litryn_format_piece *const p = litryn_format_piece_at(t, i);
        for (size_t k = 0; p->chosen && k < p->path_count; ++k)
        {
            litryn_format_command *const m = litryn_format_command_at(t, path[k]);
            m->reached = m->kind == LITRYN_FORMAT_LINK;
        }
    }
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        const size_t *const path = litryn_format_path_at(t, i);
        litryn_format_piece *const p = litryn_format_piece_at(t, i);
        for (size_t k = 0; k < p->path_count; ++k)
        {
            p->linked |= litryn_format_command_at(t, path[k])->reached;
        }
        if (p->linked)
        {
            c->first = i < c->first ? i : c->first;
            c->last = i + 1 > c->last ? i + 1 : c->last;
        }
    }
}

static litryn_result changer_init(format_changer *c)
{
    litryn_format_text *const t = c->t;

    struct
    {
        litryn_vector *vector;
        size_t size, alignment;
    } const owned[] = {{&c->old, sizeof(format_slice), _Alignof(format_slice)},
                       {&c->whole, sizeof(bool), _Alignof(bool)},
                       {&c->runs, sizeof(format_run), _Alignof(format_run)},
                       {&c->fates, sizeof(format_fate), _Alignof(format_fate)},
                       {&c->outside, sizeof(size_t), _Alignof(size_t)},
                       {&c->plain, sizeof(size_t), _Alignof(size_t)},
                       {&c->without, sizeof(size_t), _Alignof(size_t)},
                       {&c->chain, sizeof(size_t), _Alignof(size_t)},
                       {&c->inner, sizeof(size_t), _Alignof(size_t)}};

    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        TRY(litryn_vector_init(owned[i].vector, t->request.allocator, owned[i].size,
                               owned[i].alignment));
    }
    for (size_t i = 0; i < t->commands.length; ++i)
    {
        litryn_format_command *const m = litryn_format_command_at(t, i);
        m->solid = m->picked = m->troubled = m->last = 0;
        m->first = NONE;
        m->reached = false;
    }
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        litryn_format_piece_at(t, i)->linked = false;
    }
    if (c->link)
    {
        links_reach(c);
    }
    TRY(litryn_vector_reserve(&c->old, t->pieces.length));
    TRY(litryn_vector_reserve(&c->whole, t->pieces.length));
    for (size_t i = 0, next; i < t->pieces.length; i = next)
    {
        const litryn_format_piece *const p = t->pieces.data;
        bool all = true;
        for (next = i; next < t->pieces.length && p[next].paragraph == p[i].paragraph; ++next)
        {
            const format_slice slice = {p[next].path, p[next].path_count};
            all = all && !p[next].parted && !p[next].apart &&
                  p[next].kind != LITRYN_FORMAT_TROUBLE &&
                  (p[next].chosen || p[next].kind == LITRYN_FORMAT_CARRIED);
            TRY(litryn_vector_append(&c->old, &slice, 1));
            piece_count(c, next, true);
        }
        for (size_t j = i; j < next; ++j)
        {
            TRY(litryn_vector_append(&c->whole, &all, 1));
        }
    }
    return runs_find(c);
}

static void changer_destroy(format_changer *c)
{
    litryn_vector *const owned[] = {&c->old,   &c->whole,   &c->runs,  &c->fates, &c->outside,
                                    &c->plain, &c->without, &c->chain, &c->inner};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
}

litryn_result litryn_format_text_change(litryn_format_text *t, const litryn_format_change *change)
{
    TRY(commands_read(t));
    format_changer c = {.t = t,
                        .change = change,
                        .serial = ++t->changes,
                        .first = t->first,
                        .last = t->last,
                        .script = !strcmp(change->property, "script"),
                        .style = !strcmp(change->property, "style"),
                        .link = change->mark == LITRYN_FORMAT_LINK};
    c.written = c.script || c.style || c.link;
    litryn_result r = changer_init(&c);
    for (size_t i = 0; r == LITRYN_OK && i < c.runs.length; ++i)
    {
        r = run_change(&c, i);
    }
    r = r == LITRYN_OK ? neighbours_join(&c) : r;
    r = r == LITRYN_OK ? carried_settle(&c) : r;
    changer_destroy(&c);
    return r;
}
