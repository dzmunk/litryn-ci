#include "edit_fragment.h"
#include "edit_general_internal.h"
#include "source_form.h"

/* Where a block that a command puts into the text goes: a table, a picture, a displayed formula, a
 * generated list, a title, a break (EDITING "Blocks at the caret"). */

/* What may stand in a scope's body beside the text there. */
typedef enum body_kind
{
    BODY_CLOSED, /* No block: code, one paragraph's words, or literal text. */
    BODY_BLOCKS,
    BODY_TEXT /* Any too, and it is a whole text's: what goes into the text stays in it. */
} body_kind;

static body_kind body_of(const general_context *c, const scope_path *path, size_t i)
{
    static const char *const texts[] = {"paginate", "story", "frame", "line"};
    const scope *const s = &path->at[i];
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(c, s->node, name);
    if ((path->margin && !i) || name_is(name, n, texts, sizeof(texts) / sizeof(*texts)))
    {
        return BODY_TEXT;
    }
    return (s->kind == SCOPE_BLOCK || s->kind == SCOPE_CELL) && !s->literal && !s->single &&
                   !s->title && !s->caption && !litryn_general_holds_parts(c, s)
               ? BODY_BLOCKS
               : BODY_CLOSED;
}

/* Whether the block `s` holds the paragraph or block round `at` alone, a `\\block` or a `\\quote`
 * that sets it: what goes after that goes after it. */
static bool sets_one(const general_context *c, const scope *s, size_t at)
{
    const general_round held =
        s->flow ? litryn_general_round(c, s->body, at, at) : (general_round){0};
    return (held.held == GENERAL_ROUND_TEXT || held.held == GENERAL_ROUND_BLOCK) &&
           litryn_general_scope_edge(c, s, held.start, false) &&
           litryn_general_scope_edge(c, s, held.end, true);
}

/* 1 + the scope of `path` whose body takes the block, `outer` further out than the first round the
 * place `at` that may, 0 for none; `text`: the whole text's. */
static size_t taker(const general_context *c, const scope_path *path, size_t at, size_t outer,
                    bool text)
{
    for (size_t i = path->depth; i > 0; --i)
    {
        const body_kind kind = body_of(c, path, i - 1);
        const bool takes =
            text ? kind == BODY_TEXT : kind != BODY_CLOSED && !sets_one(c, &path->at[i - 1], at);
        if (takes && !outer--)
        {
            return i;
        }
        if (kind == BODY_TEXT)
        {
            break;
        }
    }
    return 0;
}

/* Whether nothing of the paragraph round `at` in the body of `s` shows after it. */
static bool ends_at(const general_context *c, const scope *s, size_t at)
{
    return litryn_general_round(c, s->body, at, at).last;
}

/* The place `at` past the scopes of `path` deeper than `level` that show nothing after it; `at`
 * itself where one does. */
static size_t past_scopes(const general_context *c, const scope_path *path, size_t level, size_t at)
{
    size_t past = at;
    for (size_t i = path->depth; i > level; --i)
    {
        if (!litryn_general_scope_edge(c, &path->at[i - 1], past, true))
        {
            return at;
        }
        past = path->at[i - 1].end;
    }
    return past;
}

/* A block being put between what a body shows before `at` and after it. */
typedef struct block_stand
{
    const scope *body;
    span at;
    bool alone; /* The caret is elsewhere: no empty paragraph goes after it for that. */
    /* The spaces its lines start with there, and those of the line the body's brace goes on. */
    litryn_vector own, closer;
    size_t text[2]; /* The first text of what it holds, in the plan's bytes. */
    size_t end;     /* Where a caret behind it stands there. */
} block_stand;

/* Those spaces: as the line of the paragraph at `beside` starts, else two more than the body's
 * command does, none for a text at the root of the document. */
static litryn_result lines_start(const general_context *c, const scope_path *path, size_t level,
                                 size_t beside, block_stand *b)
{
    static const char *const flush[] = {"paginate", "story"};
    char name[GENERAL_NAME];
    char *indent = NULL;
    size_t width = 0;
    bool blank_line = false;
    litryn_result r = litryn_form_line_indent(c->source, c->revision, c->allocator, b->body->start,
                                              &indent, &width, &blank_line);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const span line = litryn_general_level_indent(c, path, level, beside);
    r = litryn_form_put(&b->closer, indent, width);
    if (r == LITRYN_OK && line.start > b->body->open_end)
    {
        r = litryn_vector_reserve(&b->own, line.end - line.start + 1);
        r = r == LITRYN_OK ? litryn_source_copy(c->source, c->revision, line.start,
                                                line.end - line.start, b->own.data)
                           : r;
        b->own.length = r == LITRYN_OK ? line.end - line.start : 0;
    }
    else if (r == LITRYN_OK)
    {
        const size_t n = litryn_general_command_name(c, b->body->node, name);
        const bool level_with = name_is(name, n, flush, sizeof(flush) / sizeof(*flush));
        r = litryn_form_put(&b->own, indent, width + (level_with ? 0 : 2));
    }
    litryn_form_indent_release(c->allocator, indent, width);
    return r;
}

/* `count` line endings, less those `written` already, and the spaces the next line starts with. */
static litryn_result next_line(litryn_general_edit *g, unsigned count, unsigned written,
                               const litryn_vector *spaces)
{
    litryn_result r = LITRYN_OK;
    for (; r == LITRYN_OK && written < count; ++written)
    {
        r = litryn_form_put(&g->bytes, g->ending, strlen(g->ending));
    }
    return r == LITRYN_OK && spaces ? litryn_form_put(&g->bytes, spaces->data, spaces->length) : r;
}

/* The block's own lines, each started so but those of a literal text, and where its text comes to
 * stand. */
static litryn_result own_lines(const litryn_fragment *f, litryn_general_edit *g, block_stand *b)
{
    size_t length = 0;
    size_t count = 0;
    const char *const bytes = (const char *)litryn_fragment_bytes(f, &length);
    const litryn_fragment_part *const parts = litryn_fragment_parts(f, &count);
    size_t text[2] = {SIZE_MAX, SIZE_MAX};
    (void)litryn_fragment_first_text(f, text);
    const size_t places[] = {text[0], text[1],
                             count && parts[count - 1].caret ? parts[count - 1].caret : length};
    size_t *const stand[] = {&b->text[0], &b->text[1], &b->end};
    litryn_result r = LITRYN_OK;
    for (size_t from = 0; r == LITRYN_OK && from < length;)
    {
        const char *const ending = memchr(bytes + from, '\n', length - from);
        const size_t to = ending ? (size_t)(ending - bytes) : length;
        r = from && from < to && !litryn_fragment_data(f, from)
                ? litryn_form_put(&g->bytes, b->own.data, b->own.length)
                : r;
        for (size_t i = 0; i < sizeof(places) / sizeof(*places); ++i)
        {
            *stand[i] = places[i] >= from && places[i] <= to ? g->bytes.length + (places[i] - from)
                                                             : *stand[i];
        }
        r = r == LITRYN_OK ? litryn_form_put(&g->bytes, bytes + from, to - from) : r;
        r = r == LITRYN_OK && ending ? next_line(g, 1, 0, NULL) : r;
        from = to + (ending != NULL);
    }
    return r;
}

/* What a caret at the place `at` of the document stands in: the marker of an empty paragraph, the
 * empty body of a command, or text. */
static litryn_result stop_kind(const general_context *c, size_t at,
                               litryn_authored_edit_post_kind *out)
{
    size_t past = at;
    scope_path path;
    litryn_result r = litryn_general_past_marker(c, at, &past);
    r = r == LITRYN_OK ? litryn_general_path_of(c, at, &path) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const scope *const s = path.depth && !path.overflow ? &path.at[path.depth - 1] : NULL;
    *out = past != at ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
           : s && blank_between(c, s->open_end, s->close_start)
               ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
               : LITRYN_AUTHORED_EDIT_POST_TEXT;
    return r;
}

/* Whether the body of `s` is written on one line. */
static bool on_one_line(const general_context *c, const scope *s)
{
    unsigned char x = 0;
    size_t at = s->open_end;
    while (at < s->close_start && byte_at(c, at, &x) && x != '\n' && x != '\r')
    {
        ++at;
    }
    return at == s->close_start;
}

/* The block written at its place, a blank line apart from what stands beside it there and, where it
 * stands with nothing beside it in a body on one line, alone in that if it is one line itself; else
 * that body's brace goes on a line of its own. With `parted` an empty paragraph goes before it; one
 * goes after it where nothing else shows there and no caret stands behind it. The caret goes into
 * its first text, else behind it, else to what comes after. */
static litryn_result put(const general_context *c, const litryn_fragment *f, bool parted,
                         block_stand *b, litryn_general_edit *g, bool *planned)
{
    static const char *const flush[] = {"paginate"};
    static const char marker[] = "\\blankline";
    const scope *const s = b->body;
    size_t length = 0;
    const unsigned char *const bytes = litryn_fragment_bytes(f, &length);
    char name[GENERAL_NAME];
    size_t before = 0;
    size_t after = 0;
    unsigned above = 0;
    unsigned below = 0;
    litryn_result r =
        litryn_form_blanks(c->source, c->revision, b->at.start, -1, s->open_end, &before, &above);
    r = r == LITRYN_OK ? litryn_form_blanks(c->source, c->revision, b->at.end, 1, s->close_start,
                                            &after, &below)
                       : r;
    const bool first = before == s->open_end;
    const bool last = after == s->close_start;
    const bool goes_on = litryn_fragment_goes_on(f);
    const bool followed = !goes_on && !b->alone && litryn_general_scope_edge(c, s, b->at.end, true);
    const bool lines = parted || followed || !first || !last || above || below ||
                       memchr(bytes, '\n', length) ||
                       name_is(name, litryn_general_command_name(c, s->node, name), flush, 1);
    /* The spaces on its line go. */
    const size_t line = line_start(c, b->at.start);
    b->at.start = line > s->open_end ? line : s->open_end;
    unsigned char x = 0;
    while (b->at.end < s->close_start && byte_at(c, b->at.end, &x) && (x == ' ' || x == '\t'))
    {
        ++b->at.end;
    }
    r = r == LITRYN_OK && lines ? next_line(g, first ? 1 : 2, above, &b->own) : r;
    if (r == LITRYN_OK && parted)
    {
        r = litryn_general_atom(g, marker);
        r = r == LITRYN_OK ? next_line(g, 2, 0, &b->own) : r;
    }
    r = r == LITRYN_OK ? own_lines(f, g, b) : r;
    size_t caret = b->end;
    if (r == LITRYN_OK && followed)
    {
        r = next_line(g, 2, 0, &b->own);
        caret = g->bytes.length;
        r = r == LITRYN_OK ? litryn_general_atom(g, marker) : r;
    }
    r = r == LITRYN_OK && lines ? next_line(g, last ? 1 : 2, below,
                                            below  ? NULL
                                            : last ? &b->closer
                                                   : &b->own)
                                : r;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    litryn_authored_edit_post_kind kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    const bool text = b->text[0] != SIZE_MAX;
    const size_t held = text ? b->text[1] - b->text[0] : 0;
    size_t beside = 0;
    if (text)
    {
        caret = b->text[0];
        kind = held ? kind : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    else if (followed)
    {
        kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    else if (r == LITRYN_OK && !goes_on &&
             litryn_general_shown_text(c, s->body, b->at.end, true, &beside))
    {
        caret = g->bytes.length + (beside - b->at.end);
        r = stop_kind(c, beside, &kind);
    }
    else
    {
        affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    planned_edit e[2] = {{b->at.start, b->at.end, 0, g->bytes.length},
                         {s->close_start, s->close_start, g->bytes.length, 0}};
    const bool closes = lines && !last && on_one_line(c, s);
    if (r == LITRYN_OK && closes)
    {
        r = next_line(g, 1, 0, &b->closer);
        e[1].length = g->bytes.length - e[1].offset;
    }
    r = r == LITRYN_OK ? litryn_general_commit(c, e, closes ? 2 : 1, e->start + caret, affinity,
                                               kind, g, planned)
                       : r;
    g->post.length = r == LITRYN_OK ? held : 0;
    g->post.end_affinity = held ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : g->post.end_affinity;
    return r;
}

/* The plan of the block `f` put at its place, its lines as deep as the one at `beside`. */
static litryn_result put_plan(const general_context *c, const scope_path *path, size_t level,
                              size_t beside, const litryn_fragment *f, bool parted, block_stand *b,
                              litryn_authored_edit_line_ending ending, litryn_general_edit **out)
{
    litryn_general_edit *g = NULL;
    bool planned = false;
    litryn_result r = litryn_vector_init(&b->own, c->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&b->closer, c->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? lines_start(c, path, level, beside, b) : r;
    r = r == LITRYN_OK ? litryn_general_create(c->allocator, c->source, c->revision, ending, &g)
                       : r;
    if (r == LITRYN_OK)
    {
        g->pasted = true;
        r = put(c, f, parted, b, g, &planned);
    }
    litryn_vector_destroy(&b->closer);
    litryn_vector_destroy(&b->own);
    if (r != LITRYN_OK || !planned)
    {
        litryn_general_edit_destroy(g);
        return r;
    }
    *out = g;
    return LITRYN_OK;
}

/* Where the block goes in the body `s`: `first`, before all that stands there; else after the
 * paragraph round `at`, in place of an empty one, which `kept` keeps before it. */
static litryn_result place_in(const general_context *c, const scope *s, size_t at, bool first,
                              bool kept, span *out, size_t *beside)
{
    unsigned endings = 0;
    size_t start = 0;
    litryn_result r = litryn_form_blanks(c->source, c->revision, s->open_end, 1, s->close_start,
                                         &start, &endings);
    if (r == LITRYN_OK && start == s->close_start)
    {
        litryn_form_spot spot;
        r = litryn_general_vacant_line(c, s, at, &spot);
        *out = (span){spot.at, spot.at};
        *beside = s->open_end;
        return r;
    }
    if (first)
    {
        *out = (span){start, start};
        *beside = start;
        return r;
    }
    const general_round round = litryn_general_round(c, s->body, at, at);
    const bool empty = round.held == GENERAL_ROUND_MARKER && !kept;
    *out = (span){empty ? round.start : round.end, round.end};
    *beside = round.start;
    if (r == LITRYN_OK && round.held == GENERAL_ROUND_NOTHING)
    {
        /* On an empty line: as the paragraph above it starts, or the one below. */
        r = litryn_form_blanks(c->source, c->revision, at, -1, s->open_end, beside, &endings);
        *beside = *beside == s->open_end ? start : *beside;
    }
    return r;
}

litryn_result litryn_general_edit_empty_place(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    if (r != LITRYN_OK || path.overflow || !path.depth)
    {
        return r;
    }
    const scope *const s = &path.at[path.depth - 1];
    const body_kind kind = body_of(&c, &path, path.depth - 1);
    if (kind == BODY_CLOSED ||
        (kind == BODY_BLOCKS && blank_between(&c, s->open_end, s->close_start)))
    {
        return r;
    }
    const size_t from = line_start(&c, at);
    unsigned char x = 0;
    while (at < s->close_start && byte_at(&c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    const bool ends = at == s->close_start || (byte_at(&c, at, &x) && (x == '\n' || x == '\r'));
    const bool starts =
        from == s->open_end || (byte_at(&c, from - 1, &x) && (x == '\n' || x == '\r'));
    *out = starts && ends;
    return r;
}

litryn_result litryn_general_edit_block_plan(litryn_allocator allocator,
                                             const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, const litryn_fragment *f,
                                             litryn_general_block_place where, size_t outer,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out, size_t *place)
{
    if (!out || !place || !source || !syntax || !f || start > end ||
        end > litryn_source_length(source) || ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *place = start;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    c.allocator = allocator;
    size_t comment[2];
    if (r == LITRYN_OK && end && litryn_general_comment_at(&c, end - 1, comment))
    {
        /* From inside a comment, which takes nothing, it goes behind that. */
        start = start == end ? comment[1] : start;
        end = comment[1];
    }
    r = r == LITRYN_OK ? litryn_general_path_of(&c, end, &path) : r;
    if (r != LITRYN_OK || path.overflow)
    {
        return r;
    }
    /* A caret in an empty paragraph has its marker for a range, and is none. */
    size_t past = start;
    r = litryn_general_past_marker(&c, start, &past);
    start = past == end ? end : start;
    const bool breaks = where == LITRYN_GENERAL_BLOCK_BREAK;
    const size_t level = taker(&c, &path, end, outer, where == LITRYN_GENERAL_BLOCK_FIRST);
    past = level ? past_scopes(&c, &path, level, end) : end;
    if (breaks && !outer && (start < end || !level || !ends_at(&c, &path.at[level - 1], past)))
    {
        bool lines = false;
        return litryn_general_edit_paste_plan(allocator, source, revision, syntax, start, end, f,
                                              LITRYN_GENERAL_PASTE_BREAK, ending, &lines, out);
    }
    if (!level || (breaks && outer))
    {
        return LITRYN_OK;
    }
    block_stand b = {.body = &path.at[level - 1], .text = {SIZE_MAX, SIZE_MAX}};
    size_t beside = 0;
    r = r == LITRYN_OK ? place_in(&c, b.body, breaks ? past : end,
                                  where == LITRYN_GENERAL_BLOCK_FIRST, breaks, &b.at, &beside)
                       : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool parted = breaks && litryn_general_break_beside(&c, b.body->body, b.at.start);
    *place = b.at.start;
    return put_plan(&c, &path, level, beside, f, parted, &b, ending, out);
}

/* Whether the place `at` is one of the text `s`, not of a frame's in it. */
static bool of_text(const general_context *c, const scope *s, size_t at)
{
    scope_path path;
    const size_t level = litryn_general_path_of(c, at, &path) == LITRYN_OK && !path.overflow
                             ? taker(c, &path, at, 0, true)
                             : 0;
    return level && path.at[level - 1].node == s->node;
}

/* The first call of the command `name` that begins in [from, to): *at. */
static bool call_in(const general_context *c, const char *name, size_t from, size_t to, size_t *at)
{
    litryn_syntax_walk walk;
    litryn_syntax_node_info info;
    size_t unused[2];
    size_t id = litryn_syntax_tree_root(c->syntax);
    for (size_t in = id; in != LITRYN_SYNTAX_NONE && node(c, in, &info) == LITRYN_OK;
         in = info.start < from ? child_reaching(c, in, from + 1) : LITRYN_SYNTAX_NONE)
    {
        id = in; /* The innermost there; the others that begin after `from` follow it. */
    }
    if (litryn_syntax_walk_begin(c->syntax, id, &walk) != LITRYN_OK)
    {
        return false;
    }
    for (; litryn_syntax_walk_next(&walk, &info, &unused[0], &unused[1]) && info.start < to; ++id)
    {
        char word[GENERAL_NAME];
        if (info.kind == LITRYN_SYNTAX_CONSTRUCT && info.start >= from &&
            name_is(word, litryn_general_command_name(c, id, word), &name, 1))
        {
            *at = info.start;
            return true;
        }
    }
    return false;
}

litryn_result litryn_general_edit_endnotes_plan(litryn_allocator allocator,
                                                const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t from,
                                                size_t to, litryn_authored_edit_line_ending ending,
                                                litryn_general_edit **out)
{
    static const char endnotes[] = "\\endnotes";
    if (!out || !source || !syntax || from > to || to > litryn_source_length(source) ||
        ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    general_context c;
    scope_path path;
    size_t note = to;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    c.allocator = allocator;
    for (size_t at = from; r == LITRYN_OK && call_in(&c, "endnote", at, to, &at); ++at)
    {
        note = at; /* The last. */
    }
    if (r != LITRYN_OK || note == to)
    {
        return r;
    }
    r = litryn_general_path_of(&c, note, &path);
    const size_t level = r == LITRYN_OK && !path.overflow ? taker(&c, &path, note, 0, true) : 0;
    const scope *const s = level ? &path.at[level - 1] : NULL;
    bool set = !s;
    for (size_t at = note; !set && call_in(&c, "endnotes", at, s->close_start, &at); ++at)
    {
        set = of_text(&c, s, at);
    }
    if (set)
    {
        return r;
    }
    const size_t end = litryn_general_blank_start(&c, s->close_start);
    block_stand b = {.body = s, .at = {end, end}, .alone = true, .text = {SIZE_MAX, SIZE_MAX}};
    litryn_fragment *f = NULL;
    r = litryn_fragment_read(allocator, endnotes, sizeof(endnotes) - 1, &f);
    r = r == LITRYN_OK ? put_plan(&c, &path, level, note, f, false, &b, ending, out) : r;
    litryn_fragment_destroy(f);
    return r;
}
