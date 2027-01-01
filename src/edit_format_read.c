/* Selected text read with the commands round it and in it (edit_format.h). */
#include "edit_format.h"

#include <string.h>

#include "authored_children.h"
#include "command_names.h"
#include "source_edits.h"
#include "utf8.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* How far past the selection is read first, and by how much more each time. */
enum
{
    WINDOW = 64,
    WINDOW_GROWTH = 8
};

/* A node whose children are being read. */
typedef struct format_frame
{
    litryn_authored_handle node;
    litryn_authored_child_reader children;
    size_t next, count;
    size_t scope, stretch;
    bool parts; /* Text after it is another paragraph's. */
} format_frame;

typedef struct format_reader
{
    litryn_format_text *text;
    size_t from, until; /* What is read of a flow of paragraphs. */
    size_t paragraph, stretch;
    litryn_vector frames;
} format_reader;

static litryn_format_piece *piece_at(const litryn_format_text *t, size_t at)
{
    return (litryn_format_piece *)t->pieces.data + at;
}

static bool troubled(const litryn_authored_node_info *info)
{
    return info->issue_count ||
           (info->flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                           LITRYN_AUTHORED_NODE_HAS_ISSUES));
}

/* The first origin of `role` a node has, its length zero for none. */
static litryn_result origin_of(const litryn_format_text *t, litryn_authored_handle node,
                               const litryn_authored_node_info *info,
                               litryn_authored_origin_role role, litryn_authored_origin *out)
{
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; i < info->origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(t->request.authored, node, i, &at));
        if (at.role == role)
        {
            *out = at;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether a construct stands on lines of its own among paragraphs: it has their bytes as a second
 * whole origin. */
static litryn_result stands_alone(const litryn_format_text *t, litryn_authored_handle node,
                                  const litryn_authored_node_info *info, bool *out)
{
    size_t wholes = 0;
    for (size_t i = 0; i < info->origin_count; ++i)
    {
        litryn_authored_origin at;
        TRY(litryn_authored_result_origin(t->request.authored, node, i, &at));
        wholes += at.role == LITRYN_AUTHORED_ORIGIN_WHOLE;
    }
    *out = wholes > 1;
    return LITRYN_OK;
}

/* Whether `child` starts a paragraph after it in a flow, whatever stands before it. */
static litryn_result parts_flow(const litryn_format_text *t, litryn_authored_handle child,
                                bool *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(t->request.authored, child, &info));
    *out =
        info.kind == LITRYN_AUTHORED_PARAGRAPH || info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    return *out || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION
               ? LITRYN_OK
               : stands_alone(t, child, &info, out);
}

/* `gap` among those before it and those past it in the source. */
static litryn_result gap_put(litryn_vector *gaps, litryn_format_gap gap)
{
    TRY(litryn_vector_append(gaps, &gap, 1));
    litryn_format_gap *const all = gaps->data;
    for (size_t i = gaps->length - 1; i && all[i - 1].start > gap.start; --i)
    {
        all[i] = all[i - 1];
        all[i - 1] = gap;
    }
    return LITRYN_OK;
}

/* What a flow of which the children in [first, last) are read leaves out on each side, and the
 * nearest places to the selection where it does. */
static litryn_result unread_note(format_reader *r, format_frame *f, size_t first, size_t last)
{
    size_t *const unread = r->text->unread;

    const struct
    {
        size_t child;
        bool some, after; /* Any is left on this side; what is, is after the child. */
    } sides[2] = {{first, first != 0, false}, {last ? last - 1 : 0, last < f->count, last != 0}};

    for (size_t side = 0; side < 2; ++side)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        if (!sides[side].some)
        {
            continue;
        }
        TRY(litryn_authored_read_child(r->text->request.authored, f->node, sides[side].child,
                                       &f->children, &child));
        TRY(litryn_edit_node_whole(r->text->request.authored, child, &whole));
        const size_t at = whole.start + (sides[side].after ? whole.length : 0);
        const bool nearer =
            side ? at < unread[1] : unread[0] == LITRYN_FORMAT_NONE || at > unread[0];
        unread[side] = nearer ? at : unread[side];
        TRY(litryn_authored_read_child(r->text->request.authored, f->node, side ? f->count - 1 : 0,
                                       &f->children, &child));
        TRY(litryn_edit_node_whole(r->text->request.authored, child, &whole));
        const litryn_format_gap gap = {.start = side ? at : whole.start,
                                       .end = side ? whole.start + whole.length : at};
        TRY(gap.start < gap.end ? gap_put(&r->text->gaps, gap) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The children of a flow the window reaches, [f->next, f->count) of them: whole paragraphs, and of
 * a list, a table or a row whole items, rows or cells. */
static litryn_result flow_window(format_reader *r, format_frame *f)
{
    const litryn_authored_result *const authored = r->text->request.authored;
    const litryn_format_scope *const scopes = r->text->scopes.data;
    const bool items =
        f->scope != LITRYN_FORMAT_NONE && scopes[f->scope].kind == LITRYN_FORMAT_PART;
    const size_t edges[2] = {r->from, r->until};
    size_t found[2];
    for (size_t side = 0; side < 2; ++side)
    {
        /* The children that start before the edge: the last of them may hold it. */
        size_t low = 0;
        size_t high = f->count;
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            litryn_authored_handle child;
            litryn_authored_origin whole;
            TRY(litryn_authored_read_child(authored, f->node, mid, &f->children, &child));
            TRY(litryn_edit_node_whole(authored, child, &whole));
            if (whole.start < edges[side] + side)
            {
                low = mid + 1;
            }
            else
            {
                high = mid;
            }
        }
        found[side] = low;
    }
    size_t first = found[0] ? found[0] - 1 : 0;
    size_t last = found[1];
    litryn_authored_handle child;
    for (bool parts = items; first && !parts; first -= !parts)
    {
        TRY(litryn_authored_read_child(authored, f->node, first - 1, &f->children, &child));
        TRY(parts_flow(r->text, child, &parts));
    }
    for (bool parts = items; last && last < f->count && !parts; last += !parts)
    {
        TRY(litryn_authored_read_child(authored, f->node, last - 1, &f->children, &child));
        TRY(parts_flow(r->text, child, &parts));
    }
    TRY(unread_note(r, f, first, last));
    f->next = first;
    f->count = last;
    return LITRYN_OK;
}

/* The children of `node` read next, `scope` the command round them; those of a flow only as far as
 * the window reaches. */
static litryn_result enter(format_reader *r, litryn_authored_handle node, size_t scope,
                           size_t stretch, bool flow, bool parts)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->text->request.authored, node, &info));
    format_frame f = {.node = node,
                      .count = info.child_count,
                      .scope = scope,
                      .stretch = stretch,
                      .parts = parts};
    if (flow)
    {
        TRY(flow_window(r, &f));
    }
    return litryn_vector_append(&r->frames, &f, 1);
}

/* Whether only spaces, tabs and line endings stand in [start, end). */
static litryn_result bytes_blank(const litryn_format_text *t, size_t start, size_t end, bool *out)
{
    *out = true;
    for (size_t at = start; *out && at < end; ++at)
    {
        unsigned char byte;
        TRY(litryn_source_copy(t->request.source, t->request.revision, at, 1, &byte));
        *out = byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
    }
    return LITRYN_OK;
}

/* `piece` added, joined to the text before it that it goes on. `whole`, it is not parted: chosen
 * where the selection holds it, a \\verb's text where it holds any of it. */
static litryn_result piece_put(format_reader *r, const format_frame *in, litryn_format_piece piece,
                               bool whole)
{
    litryn_format_text *const t = r->text;
    const size_t start = t->request.start;
    const size_t end = t->request.end;
    const bool text = !whole && !litryn_authored_handle_is_valid(piece.node);
    piece.scope = in->scope;
    piece.paragraph = r->paragraph;
    piece.stretch = in->stretch;
    /* Text is parted where the selection starts and ends. */
    const size_t cuts[2] = {start, end};
    for (size_t i = 0; text && i < 2; ++i)
    {
        if (piece.start < cuts[i] && cuts[i] < piece.end)
        {
            litryn_format_piece before = piece;
            before.end = cuts[i];
            TRY(piece_put(r, in, before, false));
            piece.start = cuts[i];
        }
    }
    piece.chosen = start < end && (whole ? piece.start < end && piece.end > start
                                         : piece.start >= start && piece.end <= end);
    if (!piece.blank && !litryn_authored_handle_is_valid(piece.node))
    {
        TRY(bytes_blank(t, piece.start, piece.end, &piece.blank));
    }
    litryn_format_piece *const last = t->pieces.length ? piece_at(t, t->pieces.length - 1) : NULL;
    if (text && last && !litryn_authored_handle_is_valid(last->node) && last->end == piece.start &&
        last->scope == piece.scope && last->paragraph == piece.paragraph &&
        last->kind == piece.kind && last->space == piece.space && last->merges == piece.merges &&
        last->chosen == piece.chosen)
    {
        last->end = piece.end;
        last->blank = last->blank && piece.blank;
        return LITRYN_OK;
    }
    return litryn_vector_append(&t->pieces, &piece, 1);
}

/* The text of [start, end) without the spaces and tabs beside a line ending: [*from, *until). */
static litryn_result spaces_find(const litryn_format_text *t, size_t start, size_t end,
                                 size_t *from, size_t *until)
{
    const litryn_format_text_request *const q = &t->request;
    *from = start;
    *until = end;
    for (unsigned side = 0; side < 2; ++side)
    {
        unsigned char byte = 0;
        if (side ? end < t->body_end : start > t->body_start)
        {
            TRY(litryn_source_copy(q->source, q->revision, side ? end : start - 1, 1, &byte));
        }
        for (bool blank = byte == '\n' || byte == '\r'; blank && *from < *until;)
        {
            TRY(litryn_source_copy(q->source, q->revision, side ? *until - 1 : *from, 1, &byte));
            blank = byte == ' ' || byte == '\t';
            *from += blank && !side;
            *until -= blank && side;
        }
    }
    return LITRYN_OK;
}

/* Text that stands for itself, a literal group's or a fragment's in braces, as it is read: what is
 * not put yet, words from `words` on and the blanks after them from `blanks` on, `line` with a line
 * ending among those; and the last bytes read. */
typedef struct literal_text
{
    format_reader *reader;
    const format_frame *in;
    size_t at, words, blanks;
    bool line;
    unsigned char last[3];
} literal_text;

/* Puts them: the blanks with a line ending are a space, as in braces. */
static litryn_result literal_put(literal_text *g)
{
    const size_t cuts[3] = {g->words, g->line ? g->blanks : g->at, g->at};
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_format_piece piece = {.start = cuts[k],
                                           .end = cuts[k + 1],
                                           .node = litryn_authored_handle_null(),
                                           .space = k != 0,
                                           .kind = k ? LITRYN_FORMAT_CARRIED : LITRYN_FORMAT_WORDS};
        TRY(piece.start < piece.end ? piece_put(g->reader, g->in, piece, false) : LITRYN_OK);
    }
    g->words = g->blanks = g->at;
    g->line = false;
    return LITRYN_OK;
}

/* Puts the words before a character that ends a line, the last `length` bytes read, and that: it is
 * a \\newline. */
static litryn_result literal_break(literal_text *g, size_t length)
{
    const size_t end = g->at + 1;
    const size_t cuts[3] = {g->words, end - length, end};
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_format_piece piece = {.start = cuts[k],
                                           .end = cuts[k + 1],
                                           .node = litryn_authored_handle_null(),
                                           .merges = k != 0,
                                           .kind = k ? LITRYN_FORMAT_CARRIED : LITRYN_FORMAT_WORDS};
        TRY(piece.start < piece.end ? piece_put(g->reader, g->in, piece, false) : LITRYN_OK);
    }
    g->words = g->blanks = end;
    return LITRYN_OK;
}

static litryn_result literal_bytes(void *user, const unsigned char *bytes, size_t length)
{
    literal_text *const g = user;
    for (size_t i = 0; i < length; ++i, ++g->at)
    {
        g->last[0] = g->last[1];
        g->last[1] = g->last[2];
        g->last[2] = bytes[i];
        const bool ending = bytes[i] == '\n' || bytes[i] == '\r';
        if (ending || bytes[i] == ' ' || bytes[i] == '\t')
        {
            g->line |= ending;
            continue;
        }
        TRY(g->line ? literal_put(g) : LITRYN_OK);
        g->blanks = g->at + 1;
        for (size_t n = 2; n <= sizeof(g->last); ++n)
        {
            if (litryn_utf8_line_end_at(g->last + sizeof(g->last) - n, n) == n)
            {
                TRY(literal_break(g, n));
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result literal_read(format_reader *r, const format_frame *in, size_t start,
                                  size_t end)
{
    const litryn_format_text_request *const q = &r->text->request;
    literal_text g = {.reader = r, .in = in, .at = start, .words = start, .blanks = start};
    TRY(litryn_source_visit(q->source, q->revision, start, end - start, literal_bytes, &g));
    return literal_put(&g);
}

/* A Text's fragments. */
static litryn_result text_read(format_reader *r, const format_frame *in,
                               litryn_authored_handle node)
{
    const litryn_authored_result *const authored = r->text->request.authored;
    size_t count;
    TRY(litryn_authored_result_text_fragment_count(authored, node, &count));
    for (size_t i = 0; i < count;)
    {
        litryn_authored_text_fragment f;
        size_t last = i;
        bool blank = true, space = false;
        while (last < count)
        {
            TRY(litryn_authored_result_text_fragment(authored, node, last, &f));
            blank = f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                    f.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE;
            if (!blank)
            {
                break;
            }
            space |= f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
            ++last;
        }
        last += last == i;
        for (; i < last; ++i)
        {
            TRY(litryn_authored_result_text_fragment(authored, node, i, &f));
            size_t start = f.origin.start;
            size_t end = start + f.origin.length;
            if (f.has_secondary_origin)
            {
                const size_t also = f.secondary_origin.start;
                start = also < start ? also : start;
                end =
                    also + f.secondary_origin.length > end ? also + f.secondary_origin.length : end;
            }
            if (f.origin.source_entry || start == end)
            {
                continue;
            }
            if (f.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
            {
                TRY(literal_read(r, in, start, end));
                continue;
            }
            /* The words of a fragment, and the spaces before and after them. */
            size_t cuts[4] = {start, space ? end : start, end, end};
            if (!space && (f.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
                           f.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE))
            {
                TRY(spaces_find(r->text, start, end, &cuts[1], &cuts[2]));
            }
            for (size_t k = 0; k < 3; ++k)
            {
                if (k == 1 && f.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
                {
                    TRY(literal_read(r, in, cuts[1], cuts[2]));
                    continue;
                }
                const litryn_format_piece piece = {
                    .start = cuts[k],
                    .end = cuts[k + 1],
                    .node = litryn_authored_handle_null(),
                    .space = k != 1,
                    .blank = f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE,
                    .merges = f.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
                              (f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE && f.value != ' '),
                    .kind = k != 1 || f.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK
                                ? LITRYN_FORMAT_CARRIED
                            : f.kind == LITRYN_AUTHORED_TEXT_INVALID ? LITRYN_FORMAT_TROUBLE
                                                                     : LITRYN_FORMAT_WORDS};
                TRY(piece.start < piece.end ? piece_put(r, in, piece, false) : LITRYN_OK);
            }
        }
    }
    return LITRYN_OK;
}

/* A command that is one piece of its line, or, `block`, of its flow. */
static litryn_result atom_put(format_reader *r, const format_frame *in, litryn_authored_handle node,
                              litryn_format_piece_kind kind, bool block, bool apart)
{
    litryn_authored_origin whole;
    TRY(litryn_edit_node_whole(r->text->request.authored, node, &whole));
    if (whole.source_entry)
    {
        return LITRYN_OK;
    }
    r->paragraph += block;
    const litryn_format_piece piece = {.start = whole.start,
                                       .end = whole.start + whole.length,
                                       .node = node,
                                       .kind = kind,
                                       .apart = apart,
                                       .block = block};
    TRY(piece_put(r, in, piece, false));
    r->paragraph += block;
    return LITRYN_OK;
}

/* The delimiters of a command's body and what stands between them, each of length zero for none. */
typedef struct format_body
{
    litryn_authored_origin open, close, text;
} format_body;

static litryn_result body_of(const litryn_format_text *t, litryn_authored_handle node,
                             const litryn_authored_node_info *info, format_body *out)
{
    TRY(origin_of(t, node, info, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER, &out->open));
    TRY(origin_of(t, node, info, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, &out->close));
    return origin_of(t, node, info, LITRYN_AUTHORED_ORIGIN_BODY, &out->text);
}

/* A command whose text is read, from its body. A line ending beside the delimiters of a literal
 * group goes with them. */
static litryn_result scope_put(format_reader *r, const format_frame *in, litryn_format_scope scope,
                               const format_body *body, size_t *out)
{
    litryn_authored_origin whole;
    const litryn_authored_origin open = body->open;
    const litryn_authored_origin close = body->close;
    TRY(litryn_edit_node_whole(r->text->request.authored, scope.node, &whole));
    const bool group = scope.group && body->text.length;
    scope.parent = in->scope;
    scope.stretch = in->stretch;
    scope.start = whole.start;
    scope.body = open.start > whole.start ? open.start : open.start + open.length - 1;
    scope.open_end = group ? body->text.start : open.start + open.length;
    scope.close = group ? body->text.start + body->text.length : close.start;
    scope.end = close.start + close.length;
    *out = r->text->scopes.length;
    return whole.source_entry || open.source_entry || close.source_entry ||
                   scope.start >= scope.open_end || scope.open_end > scope.close ||
                   scope.close > close.start || scope.end != whole.start + whole.length
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : litryn_vector_append(&r->text->scopes, &scope, 1);
}

/* \\strong{…} and the rest a wrapper is written as; a literal group is a Content of its own. */
static litryn_result wrapper_read(format_reader *r, const format_frame *in,
                                  litryn_authored_handle node,
                                  const litryn_authored_node_info *info)
{
    static const struct
    {
        litryn_authored_kind node;
        litryn_format_kind kind;
    } kinds[] = {{LITRYN_AUTHORED_STRONG, LITRYN_FORMAT_STRONG},
                 {LITRYN_AUTHORED_EMPHASIS, LITRYN_FORMAT_EMPHASIS},
                 {LITRYN_AUTHORED_STRIKE, LITRYN_FORMAT_STRIKE},
                 {LITRYN_AUTHORED_UNDERLINE, LITRYN_FORMAT_UNDERLINE},
                 {LITRYN_AUTHORED_SUPERSCRIPT, LITRYN_FORMAT_SUPERSCRIPT},
                 {LITRYN_AUTHORED_SUBSCRIPT, LITRYN_FORMAT_SUBSCRIPT}};

    format_body body;
    litryn_format_scope scope = {.node = node};
    litryn_authored_handle text = node;
    TRY(body_of(r->text, node, info, &body));
    if (!body.open.length && info->child_count == 1)
    {
        litryn_authored_node_info content;
        TRY(litryn_authored_result_child(r->text->request.authored, node, 0, &text));
        TRY(litryn_authored_result_node(r->text->request.authored, text, &content));
        TRY(body_of(r->text, text, &content, &body));
        scope.group = true;
    }
    if (!body.open.length || !body.close.length)
    {
        return atom_put(r, in, node, LITRYN_FORMAT_TROUBLE, false, false);
    }
    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i)
    {
        scope.kind = kinds[i].node == info->kind ? kinds[i].kind : scope.kind;
    }
    size_t at;
    TRY(scope_put(r, in, scope, &body, &at));
    return enter(r, text, at, in->stretch, false, false);
}

/* What a command is, by its built-in form; a document's own command is LITRYN_FORMAT_CALL. */
typedef struct format_form
{
    enum
    {
        FORM_SCOPE,
        FORM_ATOM
    } as;

    litryn_format_kind kind;
    litryn_format_piece_kind piece;
    bool block, blocks, apart;
} format_form;

static litryn_result command_named(const litryn_format_text *t, litryn_authored_handle node,
                                   const litryn_authored_node_info *info, const char *name,
                                   bool *out)
{
    litryn_authored_origin at;
    unsigned char bytes[16];
    TRY(origin_of(t, node, info, LITRYN_AUTHORED_ORIGIN_NAME, &at));
    *out = false;
    if (at.source_entry || at.length != strlen(name) || at.length > sizeof(bytes))
    {
        return LITRYN_OK;
    }
    TRY(litryn_source_copy(t->request.source, t->request.revision, at.start, at.length, bytes));
    *out = !memcmp(bytes, name, at.length);
    return LITRYN_OK;
}

static litryn_result form_of(const litryn_format_text *t, litryn_authored_handle node,
                             const litryn_authored_node_info *info, litryn_authored_core_form core,
                             format_form *out)
{
    const format_form words = {.as = FORM_ATOM, .piece = LITRYN_FORMAT_WORDS};
    const format_form part = {.kind = LITRYN_FORMAT_PART, .block = true};
    const format_form text = {.kind = LITRYN_FORMAT_BODY, .block = true};
    const format_form box = {.kind = LITRYN_FORMAT_BODY, .block = true, .blocks = true};
    const format_form listed = {.as = FORM_ATOM, .piece = LITRYN_FORMAT_LISTED, .block = true};
    const format_form carried = {.as = FORM_ATOM, .piece = LITRYN_FORMAT_CARRIED, .block = true};
    bool named = false;
    switch (core)
    {
        case LITRYN_AUTHORED_CORE_STYLE:
            TRY(command_named(t, node, info, "format", &named));
            *out = (format_form){.kind = LITRYN_FORMAT_FORMAT};
            if (!named)
            {
                TRY(command_named(t, node, info, "color", &named));
                out->kind = named ? LITRYN_FORMAT_COLOR : LITRYN_FORMAT_NOBREAK;
            }
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_LINK:
            *out = (format_form){.kind = LITRYN_FORMAT_LINK};
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_CODE:
            *out = (format_form){.kind = LITRYN_FORMAT_CODE};
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_LISTING:
            *out = (format_form){.kind = LITRYN_FORMAT_LISTING, .block = true};
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_BLOCK:
            TRY(command_named(t, node, info, "block", &named));
            *out = (format_form){.kind = LITRYN_FORMAT_BLOCK, .block = true, .blocks = true};
            if (!named)
            {
                TRY(command_named(t, node, info, "align", &named)); /* A \\block's short form. */
            }
            if (!named)
            {
                TRY(command_named(t, node, info, "quote", &named));
                *out = named ? box : text;
            }
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_HEADING:
        case LITRYN_AUTHORED_CORE_CAPTION:
            *out = text;
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_ITEM:
        case LITRYN_AUTHORED_CORE_CELL:
            *out = box;
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_LIST:
        case LITRYN_AUTHORED_CORE_TABLE:
        case LITRYN_AUTHORED_CORE_ROW:
        case LITRYN_AUTHORED_CORE_FIGURE:
            *out = part;
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_CONTENTS:
        case LITRYN_AUTHORED_CORE_ENDNOTES:
        case LITRYN_AUTHORED_CORE_EQUATION:
            *out = listed;
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_BLANKLINE:
        case LITRYN_AUTHORED_CORE_BREAK:
            *out = carried;
            return LITRYN_OK;
        case LITRYN_AUTHORED_CORE_ANCHORED:
        case LITRYN_AUTHORED_CORE_FIGURE_VISUAL:
            *out = carried;
            return stands_alone(t, node, info, &out->block);
        default:
            /* \\ref, a page's number, a date and a note's mark are one character of their line. */
            *out = words;
            return LITRYN_OK;
    }
}

/* A command's Content: the one written after it, in *body with whether its delimiters are braces,
 * and in *more whether it is given other Content too. */
static litryn_result content_of(const litryn_format_text *t, litryn_authored_handle node,
                                const litryn_authored_node_info *info, size_t inside,
                                litryn_authored_handle *body, bool *more)
{
    const litryn_authored_result *const authored = t->request.authored;
    size_t trailing = 0;
    *body = litryn_authored_handle_null();
    *more = false;
    for (size_t i = 0; i < info->entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(authored, node, i, &entry));
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            litryn_authored_origin whole;
            TRY(litryn_edit_node_whole(authored, entry.target, &whole));
            const bool holds = inside > whole.start && inside < whole.start + whole.length;
            *body = !trailing || holds ? entry.target : *body;
            ++trailing;
            continue;
        }
        TRY(litryn_authored_result_node(authored, entry.target, &target));
        for (size_t v = 0; v < target.entry_count; ++v)
        {
            litryn_authored_entry value;
            litryn_authored_node_info kind;
            TRY(litryn_authored_result_entry(authored, entry.target, v, &value));
            TRY(litryn_authored_result_node(authored, value.target, &kind));
            *more |= kind.kind == LITRYN_AUTHORED_CONTENT_VALUE;
        }
    }
    *more |= trailing > 1;
    return LITRYN_OK;
}

/* Whether a \\verb's literal text from `start` can be parted at `at`: each half, in delimiters like
 * the ones it has, reads as its bytes. Its braces nest there, its group closes only at its closer,
 * and no line ending stands at the parting, which a literal group would drop. */
static litryn_result code_parts(const litryn_format_text *t, unsigned char delimiter, size_t start,
                                size_t at, bool *out)
{
    unsigned char sides[2];
    *out = false;
    TRY(litryn_source_copy(t->request.source, t->request.revision, at - 1, 2, sides));
    if (sides[0] == '\n' || sides[0] == '\r' || sides[1] == '\n' || sides[1] == '\r')
    {
        return LITRYN_OK;
    }
    if (delimiter != '{')
    {
        /* A group's closer is `]`, its level's `=` and `]`: text ending in the closer's own start
         * would close it early. */
        unsigned char last = sides[0];
        for (size_t i = at - 1; last == '=' && i > start; --i)
        {
            TRY(litryn_source_copy(t->request.source, t->request.revision, i - 1, 1, &last));
        }
        *out = last != ']';
        return LITRYN_OK;
    }
    size_t depth = 0;
    for (size_t i = start; i < at; ++i)
    {
        unsigned char byte;
        TRY(litryn_source_copy(t->request.source, t->request.revision, i, 1, &byte));
        if (byte == '}' && !depth)
        {
            return LITRYN_OK;
        }
        depth += byte == '{';
        depth -= byte == '}';
    }
    *out = !depth;
    return LITRYN_OK;
}

/* Where the text of a literal body, a Text for each of its lines, starts, or ends for `last`; 0 for
 * none. */
static litryn_result literal_end(const litryn_authored_result *authored, litryn_authored_handle at,
                                 bool last, size_t *out)
{
    *out = 0;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, at, &info));
    while (info.kind != LITRYN_AUTHORED_TEXT && info.child_count)
    {
        TRY(litryn_authored_result_child(authored, at, last ? info.child_count - 1 : 0, &at));
        TRY(litryn_authored_result_node(authored, at, &info));
    }
    size_t count = 0;
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        TRY(litryn_authored_result_text_fragment_count(authored, at, &count));
    }
    if (count)
    {
        litryn_authored_text_fragment f;
        TRY(litryn_authored_result_text_fragment(authored, at, last ? count - 1 : 0, &f));
        *out = f.origin.start + (last ? f.origin.length : 0);
    }
    return LITRYN_OK;
}

static litryn_result construct_read(format_reader *r, const format_frame *in,
                                    litryn_authored_handle node,
                                    const litryn_authored_node_info *info)
{
    litryn_format_text *const t = r->text;
    const litryn_authored_result *const authored = t->request.authored;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, node, &construct));
    const bool own = construct.core_form == LITRYN_AUTHORED_CORE_NONE;
    bool alone;
    TRY(stands_alone(t, node, info, &alone));
    format_frame around = *in;
    if (alone)
    {
        around.stretch = ++r->stretch;
        in = &around;
    }
    if (troubled(info) || !construct.complete ||
        litryn_authored_realized_problem(t->request.realized, node))
    {
        return atom_put(r, in, node, LITRYN_FORMAT_TROUBLE, alone, false);
    }
    litryn_authored_origin whole;
    TRY(litryn_edit_node_whole(authored, node, &whole));
    if (whole.source_entry)
    {
        return LITRYN_OK;
    }
    /* The end of the selection a command holds, for one given more than one Content. */
    const size_t ends[2] = {t->request.start, t->request.end};
    size_t inside = 0;
    for (size_t i = 0; i < 2; ++i)
    {
        inside = ends[i] > whole.start && ends[i] < whole.start + whole.length ? ends[i] : inside;
    }
    litryn_authored_handle body;
    bool more = false;
    TRY(content_of(t, node, info, inside, &body, &more));
    const bool holds = litryn_authored_handle_is_valid(body);
    format_form form = {.kind = LITRYN_FORMAT_CALL, .block = alone};
    if (own)
    {
        /* An artwork's use is an object; another built-in command here is a page of the text. */
        bool page = false;
        litryn_authored_origin name;
        unsigned char bytes[16];
        TRY(origin_of(t, node, info, LITRYN_AUTHORED_ORIGIN_NAME, &name));
        if (name.length && name.length <= sizeof(bytes) && !name.source_entry)
        {
            TRY(litryn_source_copy(t->request.source, t->request.revision, name.start, name.length,
                                   bytes));
            page = litryn_command_reserved(bytes, name.length);
        }
        if (page || litryn_authored_realized_object(t->request.realized, node))
        {
            return atom_put(r, in, node, LITRYN_FORMAT_CARRIED, alone, page);
        }
        form.as = !holds || (more && !inside) ? FORM_ATOM : FORM_SCOPE;
        more = more && holds;
    }
    else
    {
        TRY(form_of(t, node, info, construct.core_form, &form));
        more = false;
    }
    if (form.as == FORM_ATOM)
    {
        return atom_put(r, in, node, form.piece, form.block, form.apart);
    }
    litryn_authored_node_info content = {0};
    format_body written = {0};
    if (holds)
    {
        TRY(litryn_authored_result_node(authored, body, &content));
        TRY(body_of(t, body, &content, &written));
    }
    if (!written.open.length || !written.close.length || troubled(&content))
    {
        return atom_put(r, in, node, LITRYN_FORMAT_TROUBLE, form.block, false);
    }
    const bool literal = form.kind == LITRYN_FORMAT_CODE || form.kind == LITRYN_FORMAT_LISTING;
    unsigned char brace;
    TRY(litryn_source_copy(t->request.source, t->request.revision, written.open.start, 1, &brace));
    /* A use in a line whose Content is one paragraph's text stands in that line with it. */
    litryn_authored_handle flow = body;
    bool line = !form.block;
    if (own && content.child_count == 1)
    {
        litryn_authored_handle only;
        litryn_authored_node_info kind;
        TRY(litryn_authored_result_child(authored, body, 0, &only));
        TRY(litryn_authored_result_node(authored, only, &kind));
        flow = kind.kind == LITRYN_AUTHORED_PARAGRAPH ? only : body;
        line = true;
    }
    else if (own && content.child_count > 1)
    {
        line = false;
    }
    const bool block = form.block || !line;
    const litryn_format_scope scope = {.node = node,
                                       .kind = form.kind,
                                       .block = block,
                                       .blocks = form.blocks,
                                       .group = !literal && brace != '{',
                                       .held = more};
    size_t at;
    TRY(scope_put(r, in, scope, &written, &at));
    r->paragraph += block;
    const size_t stretch = block ? ++r->stretch : in->stretch;
    if (!literal)
    {
        return enter(r, flow, at, stretch, !line, block);
    }
    /* Its literal text, which the selection may part in a \\verb and takes whole in a listing. */
    const format_frame inner = {.scope = at, .stretch = stretch};
    size_t text[2];
    TRY(literal_end(authored, body, false, &text[0]));
    TRY(literal_end(authored, body, true, &text[1]));
    if (text[0] < text[1])
    {
        const litryn_format_piece piece = {
            .start = text[0],
            .end = text[1],
            .node = form.kind == LITRYN_FORMAT_LISTING ? node : litryn_authored_handle_null()};
        bool parts = form.kind == LITRYN_FORMAT_CODE;
        for (size_t i = 0; parts && i < 2; ++i)
        {
            if (piece.start < ends[i] && ends[i] < piece.end)
            {
                TRY(code_parts(t, brace, piece.start, ends[i], &parts));
            }
        }
        TRY(piece_put(r, &inner, piece, form.kind == LITRYN_FORMAT_CODE && !parts));
    }
    r->paragraph += block;
    return LITRYN_OK;
}

static litryn_result node_read(format_reader *r, const format_frame *in,
                               litryn_authored_handle node)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(r->text->request.authored, node, &info));
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH && info.kind != LITRYN_AUTHORED_CONTENT &&
        info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR &&
        info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION && info.kind != LITRYN_AUTHORED_TEXT &&
        troubled(&info))
    {
        return atom_put(r, in, node, LITRYN_FORMAT_TROUBLE, false, false);
    }
    switch (info.kind)
    {
        case LITRYN_AUTHORED_PARAGRAPH:
            ++r->paragraph;
            return enter(r, node, in->scope, ++r->stretch, false, true);
        case LITRYN_AUTHORED_CONTENT:
            return enter(r, node, in->scope, in->stretch, true, false);
        case LITRYN_AUTHORED_PARAGRAPH_SEPARATOR:
            ++r->paragraph;
            ((format_frame *)r->frames.data)[r->frames.length - 1].stretch = ++r->stretch;
            return LITRYN_OK;
        case LITRYN_AUTHORED_TEXT:
            return text_read(r, in, node);
        case LITRYN_AUTHORED_EMPHASIS:
        case LITRYN_AUTHORED_STRONG:
        case LITRYN_AUTHORED_STRIKE:
        case LITRYN_AUTHORED_UNDERLINE:
        case LITRYN_AUTHORED_SUPERSCRIPT:
        case LITRYN_AUTHORED_SUBSCRIPT:
            return wrapper_read(r, in, node, &info);
        case LITRYN_AUTHORED_MATH:
            return atom_put(r, in, node, LITRYN_FORMAT_MATHS, false, false);
        case LITRYN_AUTHORED_CONSTRUCT_INVOCATION:
            return construct_read(r, in, node, &info);
        default:
            return atom_put(r, in, node, LITRYN_FORMAT_TROUBLE, false, false);
    }
}

/* The spaces at a paragraph's start and end, and beside a piece they merge into, show nothing: they
 * are no part of its text. */
static litryn_result edges_trim(litryn_format_text *t)
{
    litryn_format_piece *const pieces = t->pieces.data;
    const litryn_format_scope *const scopes = t->scopes.data;
    const size_t count = t->pieces.length;
    for (unsigned side = 0; side < 2; ++side)
    {
        bool edge = true;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_format_piece *const p = &pieces[side ? count - 1 - i : i];
            const bool text =
                !litryn_authored_handle_is_valid(p->node) &&
                !(p->scope != LITRYN_FORMAT_NONE && scopes[p->scope].kind == LITRYN_FORMAT_CODE);
            edge = edge || p->paragraph != (side ? p + 1 : p - 1)->paragraph;
            while (edge && text && p->start < p->end)
            {
                unsigned char byte;
                TRY(litryn_source_copy(t->request.source, t->request.revision,
                                       side ? p->end - 1 : p->start, 1, &byte));
                if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
                {
                    break;
                }
                p->start += !side;
                p->end -= side;
            }
            edge = p->merges || (edge && p->start == p->end);
        }
    }
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (pieces[i].start < pieces[i].end)
        {
            pieces[kept++] = pieces[i];
        }
    }
    t->pieces.length = kept;
    return LITRYN_OK;
}

/* The selection's pieces, and the spaces of line endings among its words: one with words on both
 * sides is formatted as they are, and so is one with no words selected beside it. */
static void selection_find(litryn_format_text *t)
{
    litryn_format_piece *const pieces = t->pieces.data;
    const size_t count = t->pieces.length;
    size_t word = LITRYN_FORMAT_NONE;
    if (t->request.start == t->request.end)
    {
        /* A caret, before the text after it. */
        for (t->first = 0; t->first < count && pieces[t->first].start < t->request.start;)
        {
            ++t->first;
        }
        t->last = t->first;
        return;
    }
    t->first = t->last = count;
    for (size_t i = 0; i < count; ++i)
    {
        if (!pieces[i].chosen)
        {
            continue;
        }
        t->first = t->first == count ? i : t->first;
        t->last = i + 1;
        if (pieces[i].kind != LITRYN_FORMAT_WORDS)
        {
            word = pieces[i].kind == LITRYN_FORMAT_CARRIED ? word : LITRYN_FORMAT_NONE;
            continue;
        }
        const bool line =
            word != LITRYN_FORMAT_NONE && pieces[word].paragraph == pieces[i].paragraph;
        for (size_t k = line ? word + 1 : i; k < i; ++k)
        {
            pieces[k].kind = pieces[k].space ? LITRYN_FORMAT_WORDS : pieces[k].kind;
        }
        word = i;
    }
    bool words = false;
    for (size_t i = t->first; i < t->last; ++i)
    {
        words = words || pieces[i].kind != LITRYN_FORMAT_CARRIED;
    }
    for (size_t i = t->first; !words && i < t->last; ++i)
    {
        pieces[i].kind = pieces[i].space ? LITRYN_FORMAT_WORDS : pieces[i].kind;
    }
}

/* Which pieces each command holds, and which commands stand in a paragraph's text that goes on
 * beside them: no \\block goes round one, nor round a part of that paragraph. `parted` has a place
 * for each run of text. */
static void scopes_settle(litryn_format_text *t, bool *parted)
{
    litryn_format_scope *const scopes = t->scopes.data;
    litryn_format_piece *const pieces = t->pieces.data;
    const size_t count = t->pieces.length;
    for (size_t i = 0; i < t->scopes.length; ++i)
    {
        scopes[i].first = scopes[i].last = LITRYN_FORMAT_NONE;
    }
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t s = pieces[i].scope; s != LITRYN_FORMAT_NONE; s = scopes[s].parent)
        {
            scopes[s].first = scopes[s].first == LITRYN_FORMAT_NONE ? i : scopes[s].first;
            scopes[s].last = i + 1;
        }
    }
    for (size_t i = 0; i < t->scopes.length; ++i)
    {
        litryn_format_scope *const s = &scopes[i];
        if (s->first == LITRYN_FORMAT_NONE || !s->block ||
            (s->parent != LITRYN_FORMAT_NONE && scopes[s->parent].kind == LITRYN_FORMAT_PART))
        {
            continue;
        }
        const bool text = (s->first && pieces[s->first - 1].stretch == s->stretch) ||
                          (s->last < count && pieces[s->last].stretch == s->stretch);
        s->held |= text;
        parted[s->stretch] |= text;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const bool beside = (i && pieces[i - 1].stretch == pieces[i].stretch) ||
                            (i + 1 < count && pieces[i + 1].stretch == pieces[i].stretch);
        parted[pieces[i].stretch] |= pieces[i].kind == LITRYN_FORMAT_LISTED && beside;
    }
    for (size_t i = 0; i < count; ++i)
    {
        pieces[i].parted = parted[pieces[i].stretch];
    }
}

/* Whether the selection's neighbours are read: the next words, or trouble, on each side, with
 * nothing left unread before them. */
static bool settled(const litryn_format_text *t)
{
    const litryn_format_piece *const pieces = t->pieces.data;
    bool sides[2] = {t->unread[0] == LITRYN_FORMAT_NONE, t->unread[1] == LITRYN_FORMAT_NONE};
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        const bool solid = pieces[i].kind != LITRYN_FORMAT_CARRIED;
        sides[0] |= solid && i < t->first && pieces[i].start >= t->unread[0];
        sides[1] |= solid && i >= t->last && pieces[i].end <= t->unread[1];
    }
    return sides[0] && sides[1];
}

static litryn_result window_read(litryn_format_text *t, size_t from, size_t until)
{
    format_reader r = {.text = t, .from = from, .until = until};
    t->scopes.length = t->pieces.length = t->gaps.length = 0;
    t->unread[0] = t->unread[1] = LITRYN_FORMAT_NONE;
    litryn_result status = litryn_vector_init(&r.frames, t->request.allocator, sizeof(format_frame),
                                              _Alignof(format_frame));
    if (status == LITRYN_OK)
    {
        status = enter(&r, t->request.content, LITRYN_FORMAT_NONE, 0, true, false);
    }
    while (status == LITRYN_OK && r.frames.length)
    {
        format_frame *const top = (format_frame *)r.frames.data + r.frames.length - 1;
        if (top->next == top->count)
        {
            r.paragraph += top->parts;
            --r.frames.length;
            continue;
        }
        litryn_authored_handle child;
        status = litryn_authored_read_child(t->request.authored, top->node, top->next++,
                                            &top->children, &child);
        const format_frame in = *top; /* The frames may move. */
        status = status == LITRYN_OK ? node_read(&r, &in, child) : status;
    }
    litryn_vector_destroy(&r.frames);
    TRY(status);
    TRY(edges_trim(t));
    bool *parted;
    TRY(litryn_allocate(t->request.allocator, r.stretch + 1, 1, (void **)&parted));
    memset(parted, 0, r.stretch + 1);
    scopes_settle(t, parted);
    litryn_deallocate(t->request.allocator, parted, r.stretch + 1, 1);
    selection_find(t);
    return LITRYN_OK;
}

/* `out` for a request, nothing read of its text yet. */
static litryn_result text_start(const litryn_format_text_request *request, litryn_format_text *out)
{
    *out = (litryn_format_text){.request = *request};
    if (!request->source || !request->authored || !request->syntax ||
        request->start > request->end || request->end > litryn_source_length(request->source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_authored_result_validate_source(request->authored, 0, request->source_id,
                                               request->source));

    struct
    {
        litryn_vector *vector;
        size_t size, alignment;
    } const owned[] = {{&out->scopes, sizeof(litryn_format_scope), _Alignof(litryn_format_scope)},
                       {&out->pieces, sizeof(litryn_format_piece), _Alignof(litryn_format_piece)},
                       {&out->gaps, sizeof(litryn_format_gap), _Alignof(litryn_format_gap)}};

    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        TRY(litryn_vector_init(owned[i].vector, request->allocator, owned[i].size,
                               owned[i].alignment));
    }
    return LITRYN_OK;
}

/* The text of the request's Content. */
static litryn_result body_find(litryn_format_text *t)
{
    litryn_authored_node_info info;
    litryn_authored_origin body;
    TRY(litryn_authored_result_node(t->request.authored, t->request.content, &info));
    TRY(origin_of(t, t->request.content, &info, LITRYN_AUTHORED_ORIGIN_BODY, &body));
    if (info.kind != LITRYN_AUTHORED_CONTENT || body.source_entry ||
        t->request.start < body.start || t->request.end > body.start + body.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    t->body_start = body.start;
    t->body_end = body.start + body.length;
    return LITRYN_OK;
}

litryn_result litryn_format_text_read(const litryn_format_text_request *request,
                                      litryn_format_text *out)
{
    TRY(text_start(request, out));
    TRY(body_find(out));
    for (size_t reach = WINDOW;; reach *= WINDOW_GROWTH)
    {
        const bool before = request->start - out->body_start > reach;
        const bool after = out->body_end - request->end > reach;
        out->window[0] = before ? request->start - reach : out->body_start;
        out->window[1] = after ? request->end + reach : out->body_end;
        TRY(window_read(out, out->window[0], out->window[1]));
        if (settled(out) || (!before && !after) || reach > SIZE_MAX / WINDOW_GROWTH)
        {
            return LITRYN_OK;
        }
    }
}

/* A text read again ------------------------------------------------------------------------ */

litryn_result litryn_format_groups_written(const litryn_format_text *t, const litryn_vector *edits,
                                           litryn_vector *places)
{
    const litryn_format_scope *const scopes = t->scopes.data;
    const litryn_source_edit *const e = edits->data;
    litryn_authored_node_info info;
    format_body body;
    unsigned char brace = 0;
    TRY(litryn_authored_result_node(t->request.authored, t->request.content, &info));
    TRY(body_of(t, t->request.content, &info, &body));
    if (edits->length && body.open.length && !body.open.source_entry)
    {
        TRY(litryn_source_copy(t->request.source, t->request.revision, body.open.start, 1, &brace));
    }
    if (brace == '[')
    {
        /* All of the text is one, a note's or a block's, which holds no other. */
        return litryn_vector_append(places, &t->body_start, 1);
    }
    for (size_t i = 0, k = 0; i < t->scopes.length; ++i)
    {
        if (!scopes[i].group)
        {
            continue;
        }
        while (k < edits->length && e[k].start <= scopes[i].body &&
               e[k].start + e[k].delete_length <= scopes[i].body)
        {
            ++k;
        }
        TRY(k < edits->length && e[k].start < scopes[i].end
                ? litryn_vector_append(places, &scopes[i].open_end, 1)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}

typedef struct format_again
{
    const litryn_format_text *was;
    const litryn_format_moved *now;
} format_again;

static size_t moved(const format_again *a, size_t at)
{
    return litryn_edits_place(a->now->edits, a->now->count, at);
}

/* What the call was read as before, by its place: one piece of its kind, else words. */
static litryn_format_piece_kind made_of(const format_again *a, litryn_authored_handle call)
{
    const litryn_format_piece *const pieces = a->was->pieces.data;
    litryn_authored_origin whole;
    size_t low = 0;
    size_t high = a->was->pieces.length;
    if (litryn_edit_node_whole(a->now->authored, call, &whole) != LITRYN_OK || whole.source_entry)
    {
        return LITRYN_FORMAT_WORDS;
    }
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool before = moved(a, pieces[mid].start) < whole.start;
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    return low < a->was->pieces.length && moved(a, pieces[low].start) == whole.start &&
                   litryn_authored_handle_is_valid(pieces[low].node)
               ? pieces[low].kind
               : LITRYN_FORMAT_WORDS;
}

static bool made_object(const void *context, litryn_authored_handle call)
{
    return made_of(context, call) == LITRYN_FORMAT_CARRIED;
}

static bool made_problem(const void *context, litryn_authored_handle call)
{
    return made_of(context, call) == LITRYN_FORMAT_TROUBLE;
}

/* Only the same opening can identify the text after the change. */
static litryn_result content_find(const litryn_format_text *t, size_t at,
                                  litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    litryn_authored_origin body;
    TRY(litryn_edit_content_at(t->request.authored, at, out));
    TRY(litryn_authored_result_node(t->request.authored, *out, &info));
    TRY(origin_of(t, *out, &info, LITRYN_AUTHORED_ORIGIN_BODY, &body));
    return !body.source_entry && body.start == at ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What the caller of `a->was` set in it, set in `out`. */
static litryn_result facts_put(const format_again *a, litryn_format_text *out)
{
    const litryn_format_scope *const scopes = a->was->scopes.data;
    const litryn_format_piece *const pieces = a->was->pieces.data;
    litryn_format_scope *const commands = out->scopes.data;
    if (out->scopes.length != a->was->scopes.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < out->scopes.length; ++i)
    {
        if (commands[i].kind != scopes[i].kind || commands[i].start != moved(a, scopes[i].start))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        commands[i].fact = scopes[i].fact;
    }
    for (size_t i = 0, k = 0; i < out->pieces.length; ++i)
    {
        litryn_format_piece *const p = piece_at(out, i);
        while (k < a->was->pieces.length && moved(a, pieces[k].end) <= p->start)
        {
            ++k;
        }
        if (k == a->was->pieces.length || moved(a, pieces[k].start) > p->start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        p->shown = pieces[k].shown;
    }
    out->base = a->was->base;
    return LITRYN_OK;
}

litryn_result litryn_format_text_again(const litryn_format_text *was,
                                       const litryn_format_moved *now, litryn_format_text *out)
{
    const format_again a = {was, now};
    litryn_format_text_request request = was->request;
    request.syntax = now->syntax;
    request.authored = now->authored;
    request.revision = now->revision;
    request.start = moved(&a, request.start);
    request.end = moved(&a, request.end);
    request.realized =
        (litryn_authored_realized){.object = made_object, .context = &a, .problem = made_problem};
    TRY(text_start(&request, out));
    litryn_result r = content_find(out, moved(&a, was->body_start), &out->request.content);
    r = r == LITRYN_OK ? body_find(out) : r;
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_format_end end = was->ends[side];
        out->ends[side] = (litryn_format_end){.stands = end.stands, .at = moved(&a, end.at)};
    }
    out->window[0] = moved(&a, was->window[0]);
    out->window[1] = moved(&a, was->window[1]);
    r = r == LITRYN_OK ? window_read(out, out->window[0], out->window[1]) : r;
    out->request.realized = (litryn_authored_realized){0};
    return r == LITRYN_OK ? facts_put(&a, out) : r;
}

size_t litryn_format_scope_holding(const litryn_format_text *t, size_t at)
{
    const litryn_format_scope *const scopes = t->scopes.data;
    size_t found = LITRYN_FORMAT_NONE;
    for (size_t i = 0; i < t->scopes.length; ++i)
    {
        /* A command comes after the one round it. */
        found = scopes[i].open_end <= at && at <= scopes[i].close ? i : found;
    }
    return found;
}

void litryn_format_text_destroy(litryn_format_text *t)
{
    litryn_vector *const owned[] = {&t->scopes,  &t->pieces, &t->gaps, &t->commands,
                                    &t->options, &t->paths,  &t->bytes};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    *t = (litryn_format_text){0};
}
