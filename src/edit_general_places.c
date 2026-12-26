#include "edit_general_internal.h"

/* What the general edit answers about places of the source: what stands beside a caret or alone in
 * a paragraph, a line or a block, and what may go with it. */

litryn_result litryn_general_edit_note_ending(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              size_t *length)
{
    if (!source || !syntax || !length || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    size_t comment[2];
    unsigned char ending[2] = {0, 0};
    const bool ends = at && litryn_general_comment_at(&c, at - 1, comment) && comment[1] == at &&
                      byte_at(&c, at, &ending[0]);
    (void)byte_at(&c, at + 1, &ending[1]);
    *length = !ends ? 0 : ending[0] == '\r' && ending[1] == '\n' ? 2 : 1;
    return LITRYN_OK;
}

/* The calls lying whole in [from, to) below `id`, the outermost only: *count of them, the last's
 * extent in [*start, *end). */
static litryn_result calls_within(const general_context *c, size_t id, size_t from, size_t to,
                                  size_t *count, size_t *start, size_t *end, size_t *call)
{
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            return r;
        }
        const size_t e = info.start + info.length;
        if (e <= from || info.kind == LITRYN_SYNTAX_TOKEN)
        {
            continue;
        }
        if (from <= info.start && e <= to &&
            (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
             info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
        {
            ++*count;
            *start = info.start;
            *end = e;
            *call = child;
            continue;
        }
        r = calls_within(c, child, from, to, count, start, end, call);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

/* What stands of [from, to) in `id`'s children: false for more than a space's source
 * (litryn_general_edit_space), and, unless `noted` is to tell of it, for a comment. `end`: where
 * the innermost inline command holding `id` ends. */
static bool space_alone(const general_context *c, size_t id, size_t from, size_t to, size_t end,
                        size_t depth, bool *noted, litryn_general_edit_space *out)
{
    for (size_t child = child_reaching(c, id, from + 1); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info part;
        if (node(c, child, &part) != LITRYN_OK)
        {
            return false;
        }
        if (part.start >= to)
        {
            break;
        }
        if (part.kind == LITRYN_SYNTAX_TOKEN || part.kind == LITRYN_SYNTAX_TRIVIA)
        {
            continue; /* An inline command's brace: what else has one is not gone into for part. */
        }
        if (part.kind == LITRYN_SYNTAX_COMMENT && noted)
        {
            *noted = true;
            continue;
        }
        const size_t last = part.start + part.length;
        if (part.kind == LITRYN_SYNTAX_SPACE || part.kind == LITRYN_SYNTAX_RAW_CONTENT ||
            part.kind == LITRYN_SYNTAX_SOFT_NEWLINE || part.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD)
        {
            out->end = out->alone ? out->end : end;
            out->alone = true;
            for (size_t at = part.start > from ? part.start : from;
                 part.kind != LITRYN_SYNTAX_SPACE && at < last && at < to; ++at)
            {
                unsigned char b = 0;
                if (!byte_at(c, at, &b) || !blank(b))
                {
                    return false;
                }
                out->line = out->line || b == '\n' || b == '\r';
            }
            continue;
        }
        scope held;
        const bool command = litryn_general_scope_of(c, child, &part, &held) &&
                             (held.kind == SCOPE_INLINE || held.kind == SCOPE_LITERAL);
        if (depth == GENERAL_DEPTH ||
            (!command && part.kind != LITRYN_SYNTAX_LITERAL && (part.start > from || last < to)) ||
            !space_alone(c, command ? held.body : child, from, to, command ? held.end : end,
                         depth + 1, noted, out))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_general_edit_space_of(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t from, size_t to,
                                           litryn_general_edit_space *out)
{
    if (!source || !syntax || !out || from >= to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    *out = (litryn_general_edit_space){.end = SIZE_MAX};
    out->alone = space_alone(&c, 0, from, to, SIZE_MAX, 0, NULL, out) && out->alone;
    return LITRYN_OK;
}

/* Whether nothing stands in [from, to) of the text of `s` but blank bytes and comments, *some where
 * there are any, and the braces of inline commands. */
static bool blank_within(const general_context *c, const scope *s, size_t from, size_t to,
                         bool *some)
{
    litryn_general_edit_space blank = {.end = SIZE_MAX};
    bool noted = false;
    const bool alone = from >= to || space_alone(c, s->body, from, to, SIZE_MAX, 0, &noted, &blank);
    *some = *some || blank.alone || noted;
    return alone;
}

litryn_result litryn_general_edit_left_blank(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t from,
                                             size_t to, size_t at, litryn_vector *out)
{
    if (!source || !syntax || !out || from > to || at < from || at > to ||
        to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_result r = litryn_general_path_of(&c, at, &path);
    for (size_t k = path.depth; r == LITRYN_OK && !path.overflow && k > 0; --k)
    {
        const scope *const s = &path.at[k - 1];
        litryn_general_edit_round round = {s->start, s->open_end, s->close_start, s->end, false};
        if (s->kind != SCOPE_INLINE ||
            !blank_within(&c, s, s->open_end, from < s->close_start ? from : s->close_start,
                          &round.blank) ||
            !blank_within(&c, s, to > s->open_end ? to : s->open_end, s->close_start, &round.blank))
        {
            break;
        }
        r = litryn_vector_append(out, &round, 1);
    }
    return r;
}

/* Whether a `\\-` of prose ends at `at`. */
static bool hyphen_escaped(const general_context *c, size_t at)
{
    unsigned char pair[2];
    if (at < 2 || !byte_at(c, at - 1, &pair[1]) || pair[1] != '-' || !byte_at(c, at - 2, pair) ||
        pair[0] != '\\')
    {
        return false;
    }
    litryn_syntax_node_info leaf = {0};
    for (size_t id = litryn_syntax_tree_root(c->syntax);
         id != LITRYN_SYNTAX_NONE && node(c, id, &leaf) == LITRYN_OK;
         id = child_reaching(c, id, at - 1))
    {
    }
    return leaf.kind == LITRYN_SYNTAX_PROSE_ESCAPE && leaf.start == at - 2;
}

/* The first bytes, at most `count`, of the edited text from where edit `k` begins; how many. */
static size_t edited_bytes(const general_context *c, const litryn_vector *edits, size_t k,
                           unsigned char *out, size_t count)
{
    const litryn_source_edit *const e = edits->data;
    size_t at = e[k].start;
    size_t length = 0;
    while (length < count)
    {
        if (k < edits->length && e[k].start == at)
        {
            for (size_t i = 0; i < e[k].insert_length && length < count; ++i)
            {
                out[length++] = ((const unsigned char *)e[k].insert)[i];
            }
            at += e[k++].delete_length;
        }
        else if (byte_at(c, at++, out + length))
        {
            ++length;
        }
        else
        {
            break;
        }
    }
    return length;
}

/* Whether only blanks stand before `at` on its line, or an edit that ends at `kept` among them. */
static bool line_opens(const general_context *c, size_t kept, size_t at)
{
    unsigned char b = ' ';
    while (at > kept && byte_at(c, at - 1, &b) && (b == ' ' || b == '\t'))
    {
        --at;
    }
    return at == kept || b == '\n' || b == '\r';
}

litryn_result litryn_general_edit_hyphens(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, litryn_vector *edits,
                                          size_t *caret)
{
    if (!source || !syntax || !edits || !caret)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    size_t kept = 0; /* Where the source after the edits before this one begins, and its place in
                      * the edited text. */
    size_t made = 0;
    for (size_t k = 0; k < edits->length; ++k)
    {
        litryn_source_edit *const e = (litryn_source_edit *)edits->data + k;
        const size_t at = e->start;
        const size_t place = made + (at - kept);
        const bool escaped = at >= kept + 2 && hyphen_escaped(&c, at);
        const bool opens = escaped && line_opens(&c, kept, at - 2);
        kept = at + e->delete_length;
        made = place + e->insert_length;
        if (!escaped)
        {
            continue;
        }
        unsigned char was = 0;
        unsigned char now[2] = {0, 0};
        (void)byte_at(&c, at, &was);
        (void)edited_bytes(&c, edits, k, now, 2);
        if ((was == '-') == (now[0] == '-'))
        {
            continue;
        }
        /* Of a parted `\\--` its backslash; the soft hyphen, or of one that opens its line before
         * two hyphens the hyphen alone, since `--` there would open a comment. */
        const bool half = opens && now[0] == '-' && now[1] == '-';
        litryn_source_edit taken = {.start = at - (half ? 1 : 2),
                                    .delete_length = was == '-' || half ? 1 : 2};
        if (!half && litryn_general_bare_command_before(&c, at - 2))
        {
            taken.insert = LITRYN_EDIT_NAME_END;
            taken.insert_length = sizeof(LITRYN_EDIT_NAME_END) - 1;
        }
        if (*caret >= place)
        {
            /* Before the two hyphens of a `\\--` is before its backslash. */
            *caret = half && *caret == place ? place - 2
                                             : *caret - taken.delete_length + taken.insert_length;
        }
        made = made - taken.delete_length + taken.insert_length;
        if (!taken.insert_length && taken.start + taken.delete_length == at)
        {
            /* One edit with what follows it, as what is typed is one. */
            e->start = taken.start;
            e->delete_length += taken.delete_length;
            continue;
        }
        const litryn_result r = litryn_vector_append(edits, &taken, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
        litryn_source_edit *const list = edits->data;
        memmove(list + k + 1, list + k, (edits->length - 1 - k) * sizeof(*list));
        list[k++] = taken;
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_same_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t a,
                                                 size_t b, bool *same)
{
    if (!source || !syntax || !same || a > litryn_source_length(source) ||
        b > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *same = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path pa;
    scope_path pb;
    litryn_result r = litryn_general_path_of(&c, a, &pa);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, b, &pb) : r;
    if (r != LITRYN_OK || pa.overflow || pb.overflow)
    {
        return r;
    }
    size_t i = 0;
    size_t j = 0;
    for (;;)
    {
        while (i < pa.depth && (pa.at[i].kind == SCOPE_INLINE || pa.at[i].kind == SCOPE_LITERAL))
        {
            ++i;
        }
        while (j < pb.depth && (pb.at[j].kind == SCOPE_INLINE || pb.at[j].kind == SCOPE_LITERAL))
        {
            ++j;
        }
        if (i == pa.depth || j == pb.depth)
        {
            if (i != pa.depth || j != pb.depth)
            {
                return LITRYN_OK;
            }
            /* No blank line between: one paragraph. */
            unsigned char x = 0;
            size_t lines = 0;
            for (size_t at = a < b ? a : b; at < (a < b ? b : a) && lines < 2; ++at)
            {
                if (!byte_at(&c, at, &x))
                {
                    return LITRYN_OK;
                }
                lines = x == '\n' ? lines + 1 : x == ' ' || x == '\t' || x == '\r' ? lines : 0;
            }
            *same = lines < 2;
            return LITRYN_OK;
        }
        if (pa.at[i].node != pb.at[j].node)
        {
            return LITRYN_OK;
        }
        ++i;
        ++j;
    }
}

/* Whether node `id` holds prose text of its own: a text run, not blank, at any depth outside
 * arguments, also in a body a missing brace leaves open. */
static litryn_result holds_prose(const general_context *c, size_t id, bool *out)
{
    for (size_t child = first_child(c, id); child != LITRYN_SYNTAX_NONE && !*out;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (info.kind == LITRYN_SYNTAX_RAW_CONTENT || litryn_general_group_words(c, id, &info))
        {
            unsigned char b;
            for (size_t i = info.start; !*out && i < info.start + info.length; ++i)
            {
                *out = byte_at(c, i, &b) && !blank(b);
            }
            continue;
        }
        r = info.kind == LITRYN_SYNTAX_ARGUMENTS ? LITRYN_OK : holds_prose(c, child, out);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_lone_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, size_t *start, size_t *end, bool *found)
{
    if (!source || !syntax || !start || !end || !found || from > to ||
        to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    size_t count = 0;
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_result r =
        calls_within(&c, litryn_syntax_tree_root(syntax), from, to, &count, start, end, &call);
    bool prose = false;
    if (r == LITRYN_OK && count == 1)
    {
        r = holds_prose(&c, call, &prose);
    }
    *found = r == LITRYN_OK && count == 1 && !prose && !litryn_general_inline_call(&c, call) &&
             blank_between(&c, from, *start) && blank_between(&c, *end, to);
    return r;
}

/* The outermost call starting (`forward`) or ending at `at` within `id`; *alone, whether it stands
 * on lines of its own, *info then its extent with its line's ending. */
static litryn_result call_at(const general_context *c, size_t id, size_t at, bool forward,
                             size_t *call, litryn_syntax_node_info *info, bool *alone)
{
    for (size_t child = child_reaching(c, id, at); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info held;
        litryn_result r = node(c, child, &held);
        if (r != LITRYN_OK || held.start > at)
        {
            return r;
        }
        const size_t e = held.start + held.length;
        if (held.kind == LITRYN_SYNTAX_CONSTRUCT && (forward ? held.start == at : e == at))
        {
            *call = child;
            *info = held;
            *alone = false;
            return LITRYN_OK;
        }
        if (held.kind != LITRYN_SYNTAX_TOKEN)
        {
            r = call_at(c, child, at, forward, call, info, alone);
            if (r != LITRYN_OK || *call != LITRYN_SYNTAX_NONE)
            {
                if (r == LITRYN_OK && held.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT &&
                    info->start == held.start)
                {
                    info->length = held.length;
                    *alone = true;
                }
                return r;
            }
        }
    }
    return LITRYN_OK;
}

/* Past the empty paragraph's marker starting at `at`, *past; `at` itself where none does. */
static litryn_result past_marker(const general_context *c, size_t at, size_t *past)
{
    static const char *const marker[] = {"blankline"};
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info = {0};
    bool alone = false;
    char name[GENERAL_NAME];
    litryn_result r =
        call_at(c, litryn_syntax_tree_root(c->syntax), at, true, &call, &info, &alone);
    *past = at;
    if (r == LITRYN_OK && call != LITRYN_SYNTAX_NONE &&
        name_is(name, litryn_general_command_name(c, call, name), marker, 1))
    {
        r = node(c, call, &info);
        *past = info.start + info.length;
    }
    return r;
}

/* Calls a key beside selects before it takes them: displayed maths, an object and a figure
 * without a caption, which holds no text a key could reach. */
static const char *const apart_names[] = {
    "equation", "image",     "group",    "rectangle", "ellipse",  "line",    "path",
    "union",    "intersect", "subtract", "figure",    "contents", "endnotes"};

/* The call standing apart starting (`forward`) or ending at `at`: *found, its extent with its
 * line's ending in [*start, *end), the call's own ending at *call_end. */
static litryn_result apart_at(const general_context *c, size_t at, bool forward, size_t *start,
                              size_t *end, size_t *call_end, bool *found)
{
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info = {0};
    bool alone = false;
    const litryn_result r =
        call_at(c, litryn_syntax_tree_root(c->syntax), at, forward, &call, &info, &alone);
    if (r != LITRYN_OK || call == LITRYN_SYNTAX_NONE || !alone || info.flags)
    {
        return r;
    }
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(c, call, name);
    litryn_syntax_node_info own;
    litryn_result named = node(c, call, &own);
    bool prose = false;
    if (named == LITRYN_OK && n == 6 && !memcmp(name, "figure", 6))
    {
        named = holds_prose(c, call, &prose);
    }
    if (named == LITRYN_OK && !prose &&
        name_is(name, n, apart_names, sizeof(apart_names) / sizeof(*apart_names)))
    {
        *start = info.start;
        *end = info.start + info.length;
        *call_end = own.start + own.length;
        *found = true;
    }
    return named;
}

static litryn_result apart_context(const litryn_source *source, litryn_u64 revision,
                                   const litryn_syntax_tree *syntax, general_context *c)
{
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    *c = (general_context){.source = source,
                           .revision = revision,
                           .syntax = syntax,
                           .length = litryn_source_length(source)};
    return LITRYN_OK;
}

litryn_result litryn_general_edit_call_apart(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             bool forward, size_t *start, size_t *end,
                                             size_t *call_end, bool *found)
{
    if (!source || !syntax || !start || !end || !call_end || !found ||
        at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    general_context c;
    litryn_result r = apart_context(source, revision, syntax, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t edge = at;
    bool line = false;
    unsigned char b;
    while (forward ? edge < c.length && byte_at(&c, edge, &b) && blank(b)
                   : edge && byte_at(&c, edge - 1, &b) && blank(b))
    {
        line = line || b == '\n' || b == '\r';
        edge = forward ? edge + 1 : edge - 1;
    }
    if (!line)
    {
        return LITRYN_OK;
    }
    /* An empty paragraph's marker after the caret goes by itself (EDITING "Empty blocks"). */
    if (!forward)
    {
        size_t past;
        r = past_marker(&c, at, &past);
        if (r != LITRYN_OK || past != at)
        {
            return r;
        }
    }
    return apart_at(&c, edge, forward, start, end, call_end, found);
}

/* Whether [from, to) holds a blank line, which separates two paragraphs. */
static bool blank_line_within(const general_context *c, size_t from, size_t to)
{
    size_t lines = 0;
    unsigned char b;
    unsigned char last = 0;
    for (size_t i = from; i < to && lines < 2 && byte_at(c, i, &b); ++i)
    {
        lines = blank(b) ? lines + (b == '\r' || (b == '\n' && last != '\r')) : 0;
        last = b;
    }
    return lines > 1;
}

litryn_result litryn_general_edit_empty_line(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *at)
{
    if (!source || !syntax || !at || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *at = SIZE_MAX;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_result r = litryn_general_path_of(&c, start, &path);
    if (r != LITRYN_OK || path.overflow)
    {
        return r;
    }
    size_t k = path.depth;
    while (k && path.at[k - 1].start >= start)
    {
        --k; /* Deleted with it. */
    }
    const size_t held = k;
    while (k && path.at[k - 1].kind == SCOPE_INLINE)
    {
        --k;
    }
    const bool wrapped = k < held;
    const scope *const own = k ? &path.at[k - 1] : NULL;
    if (!own || own->kind == SCOPE_LITERAL || end > own->close_start ||
        (!wrapped && blank_between(&c, own->open_end, start) &&
         blank_between(&c, end, own->close_start)))
    {
        return LITRYN_OK;
    }
    bool object = false;
    r = own->single || own->caption
            ? litryn_general_edit_held_call(source, revision, syntax, own->open_end,
                                            own->close_start, NULL, &object)
            : LITRYN_OK;
    *at = r != LITRYN_OK || object ? SIZE_MAX : wrapped ? path.at[k].start : start;
    return r;
}

litryn_result litryn_general_edit_enter_over(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, litryn_general_enter_over *out)
{
    if (!source || !syntax || !out || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_enter_over){0};
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path a;
    scope_path b;
    litryn_result r = litryn_general_path_of(&c, start, &a);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, end, &b) : r;
    if (r != LITRYN_OK || a.overflow || b.overflow)
    {
        return r;
    }
    size_t k = a.depth;
    while (k && a.at[k - 1].kind == SCOPE_INLINE)
    {
        --k;
    }
    if (!k || k > b.depth || a.at[k - 1].node != b.at[k - 1].node)
    {
        return LITRYN_OK;
    }
    const scope *own = &a.at[k - 1];
    out->caption = own->caption;
    if (own->literal || own->close_start == own->end || !(own->single || own->caption || own->item))
    {
        return LITRYN_OK;
    }
    const bool caret = start == end;
    /* The wrappers holding the range's text alone go with it. */
    for (size_t i = a.depth; i > k && blank_between(&c, a.at[i - 1].open_end, start); --i)
    {
        start = a.at[i - 1].start;
    }
    for (size_t i = b.depth; i > k && b.at[i - 1].kind != SCOPE_BLOCK &&
                             blank_between(&c, end, b.at[i - 1].close_start);
         --i)
    {
        end = b.at[i - 1].end;
    }
    if (caret)
    {
        size_t ending = end;
        size_t past = end; /* An empty paragraph's caret stands before its marker. */
        r = own->item ? litryn_general_paragraph_end(&c, own->body, end, &ending) : r;
        r = r == LITRYN_OK && own->item ? past_marker(&c, end, &past) : r;
        out->followed = r == LITRYN_OK && own->item && past == end &&
                        blank_between(&c, end, ending) &&
                        !blank_between(&c, own->open_end, start) &&
                        !blank_between(&c, ending, own->close_start);
        return r;
    }
    out->whole =
        blank_between(&c, own->open_end, start) && blank_between(&c, end, own->close_start);
    out->start = start;
    out->end = end;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_noted_line(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *at)
{
    if (!source || !syntax || !at || start > end || end > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *at = SIZE_MAX;
    general_context c;
    scope_path path;
    litryn_result r = apart_context(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, start, &path) : r;
    if (r == LITRYN_OK && !path.overflow && path.depth)
    {
        *at = litryn_general_noted_line(&c, &path.at[path.depth - 1], start, end);
    }
    return r;
}

litryn_result litryn_general_edit_empty_block(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_general_empty_block *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_empty_block){0};
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    size_t past;
    litryn_result r = litryn_general_path_of(&c, at, &path);
    r = r == LITRYN_OK ? past_marker(&c, at, &past) : r;
    if (r != LITRYN_OK || path.overflow || !path.depth)
    {
        return r;
    }
    size_t k = path.depth - 1;
    const scope *own = &path.at[k];
    span notes;
    span after_it = {0};
    /* An empty paragraph written out in it, comments on one side of it at most, is nothing more. */
    const bool vacant =
        past == at ? litryn_general_notes_alone(&c, own->open_end, own->close_start, &notes)
                   : litryn_general_notes_alone(&c, own->open_end, at, &notes) &&
                         litryn_general_notes_alone(&c, past, own->close_start, &after_it) &&
                         (notes.start == notes.end || after_it.start == after_it.end);
    notes = after_it.start < after_it.end ? after_it : notes;
    const bool noted = vacant && notes.start < notes.end;
    if (!vacant || !(own->flow || (own->item && noted)))
    {
        return LITRYN_OK;
    }
    /* With it go the blocks around it that hold nothing else, and an item's list. */
    while (k && (path.at[k - 1].flow || path.at[k].item) &&
           blank_between(&c, path.at[k - 1].open_end, path.at[k].start) &&
           blank_between(&c, path.at[k].end, path.at[k - 1].close_start))
    {
        --k;
    }
    const size_t start = path.at[k].start;
    const size_t end = path.at[k].end;
    const size_t floor = k ? path.at[k - 1].open_end : 0;
    const size_t limit = k ? path.at[k - 1].close_start : c.length;
    const size_t after = skip_blank(&c, end, limit);
    size_t before = start;
    unsigned char b;
    while (before > floor && byte_at(&c, before - 1, &b) && blank(b))
    {
        --before;
    }
    /* Between what stands on either side one blank line stays, the one after the block, else the
     * one before, else one is written; none is needed at the text's start or end. */
    const bool follows = before == floor || (after != limit && !blank_line_within(&c, end, after));
    const bool parted = before == floor || blank_line_within(&c, before, start);
    out->paragraph = true;
    out->separate = follows && !parted;
    out->start = follows && parted ? start : before;
    out->end = follows ? after : end;
    if (noted)
    {
        const size_t line = line_start(&c, start);
        out->from = notes.start;
        out->to = notes.end;
        out->line = line && byte_at(&c, line - 1, &b) && b != '\n' && b != '\r';
        out->start = out->line ? line : start;
        out->end = line_end(&c, end);
        out->separate = !own->item && before != floor && after != limit &&
                        !blank_line_within(&c, before, start) && !blank_line_within(&c, end, after);
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_vacant(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool shapes,
                                         size_t *place, bool *own)
{
    if (!source || !syntax || !place || !own || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *place = at;
    *own = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    litryn_result r = litryn_general_path_of(&c, at, &path);
    if (r != LITRYN_OK || path.overflow || !path.depth)
    {
        return r;
    }
    const scope *body = &path.at[path.depth - 1];
    const bool blank = blank_between(&c, body->open_end, body->close_start);
    if (body->literal || (!blank && (!shapes || !blank_between(&c, at, body->close_start))))
    {
        return LITRYN_OK;
    }
    unsigned char ending = 0;
    if (!blank && byte_at(&c, at - 1, &ending) && (ending == '\n' || ending == '\r'))
    {
        *own = true; /* The line below the comments the body holds. */
        return LITRYN_OK;
    }
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(&c, body->node, name);
    static const char *const flows[] = {"paginate"};
    size_t line;
    r = litryn_form_vacant_line(source, revision, blank ? body->open_end : at, body->close_start,
                                &line, own);
    *own |= name_is(name, n, flows, 1);
    *place = *own ? line : at;
    return r;
}

/* Whether a line of the body opening at `open` starts at `at`, past spaces. */
static bool starts_line(const general_context *c, size_t open, size_t at)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && (x == ' ' || x == '\t'))
    {
        --at;
    }
    return at > open && byte_at(c, at - 1, &x) && blank(x);
}

litryn_result litryn_general_edit_object_place(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t at,
                                               bool first, litryn_form_spot *out, bool *literal)
{
    if (!source || !syntax || !out || !literal || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_form_spot){.at = at};
    *literal = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    const litryn_result r = litryn_general_path_of(&c, at, &path);
    if (r != LITRYN_OK || path.overflow)
    {
        return r;
    }
    /* Out of the commands it opens: a heading holds no object before its words. */
    size_t depth = path.depth;
    for (; depth; --depth)
    {
        const scope *s = &path.at[depth - 1];
        const bool opens =
            s->literal ? out->at == s->open_end : blank_between(&c, s->open_end, out->at);
        if (!opens || !(s->literal || (first && (s->kind == SCOPE_INLINE || s->flow))))
        {
            break;
        }
        out->at = s->start;
    }
    const scope *body = depth ? &path.at[depth - 1] : NULL;
    *literal = body && body->literal;
    if (!first || !body || body->literal || body->kind != SCOPE_BLOCK)
    {
        return LITRYN_OK;
    }
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(&c, body->node, name);
    static const char *const flows[] = {"paginate"};
    static const char *const bodies[] = {"item", "block", "quote"};
    out->deeper = name_is(name, n, bodies, sizeof(bodies) / sizeof(*bodies));
    out->own = out->deeper ? starts_line(&c, body->open_end, out->at) : name_is(name, n, flows, 1);
    if (!out->own || !blank_between(&c, out->at, body->close_start))
    {
        return LITRYN_OK;
    }
    /* Last in a text with no words: its first line holding nothing. */
    bool lines;
    const size_t from = blank_between(&c, body->open_end, out->at) ? body->open_end : out->at;
    return litryn_form_vacant_line(source, revision, from, body->close_start, &out->at, &lines);
}

/* Whether a join over [from, to) below `id` would take what it may not: a call that is a thing of
 * its own, a figure's, a table's or a spread's edge, or text: any when the range is `broken` by a
 * blank line, more than one character when not. */
static litryn_result held_call_within(const general_context *c, size_t id, size_t from, size_t to,
                                      bool broken, bool *out)
{
    for (size_t child = child_reaching(c, id, from); child != LITRYN_SYNTAX_NONE && !*out;
         child = next_sibling(c, child))
    {
        litryn_syntax_node_info info;
        litryn_result r = node(c, child, &info);
        if (r != LITRYN_OK || info.start >= to)
        {
            return r;
        }
        const bool words =
            info.kind == LITRYN_SYNTAX_RAW_CONTENT || litryn_general_group_words(c, id, &info);
        const size_t e = info.start + info.length;
        if (e <= from || info.kind == LITRYN_SYNTAX_TOKEN || in_free(c, info.start, e))
        {
            continue;
        }
        if (words)
        {
            /* Text a key would take besides the character beside the caret, as where a body a
             * missing brace left open is read as markup between two paragraphs. Bytes past ASCII
             * in a row count once: they may be one grapheme, or a malformed run's one stand-in. */
            size_t shown = 0;
            unsigned char b;
            unsigned char last = 0;
            for (size_t i = info.start > from ? info.start : from; i < e && i < to; ++i)
            {
                if (!byte_at(c, i, &b))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                shown += !blank(b) && (b < 0x80 || last < 0x80);
                last = b;
            }
            *out = shown > (broken ? 0 : 1);
            continue;
        }
        const bool whole = from <= info.start && e <= to &&
                           (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
                            info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT);
        if (whole && info.start == from && e == to)
        {
            /* The range's own call, unless it holds text of its own (a spread, a figure with
             * its caption): an object or a field goes whole. */
            r = holds_prose(c, child, out);
            if (r != LITRYN_OK)
            {
                return r;
            }
            continue;
        }
        if (whole)
        {
            *out = !litryn_general_inline_call(c, child); /* It would join the text too. */
            continue;
        }
        /* Its first or last byte in the range, the call not whole in it. */
        const bool crossed = (info.start >= from && info.start < to) || (e > from && e <= to);
        if (crossed && (info.kind == LITRYN_SYNTAX_CONSTRUCT ||
                        info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
        {
            /* A join reaching through a figure's, a table's or a spread's edge would bring text
             * into it or out of it (a paragraph after a figure into its caption). */
            static const char *const own[] = {"figure", "table", "spread", "page", "group"};
            char name[GENERAL_NAME];
            const size_t n = litryn_general_command_name(c, child, name);
            if (name_is(name, n, own, sizeof(own) / sizeof(*own)))
            {
                *out = true;
                continue;
            }
        }
        r = held_call_within(c, child, from, to, broken, out);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_general_edit_held_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, const litryn_vector *free, bool *found)
{
    if (!source || !syntax || !found || from > to || to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *found = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source),
                               .free = free};
    /* The range one call fills alone, spacing aside, is that call's (the object or field beside
     * the caret, taken whole): it holds no other. */
    size_t start = from;
    size_t end = to;
    unsigned char b;
    while (start < end && byte_at(&c, start, &b) && blank(b))
    {
        ++start;
    }
    while (end > start && byte_at(&c, end - 1, &b) && blank(b))
    {
        --end;
    }
    return held_call_within(&c, litryn_syntax_tree_root(syntax), start, end,
                            blank_line_within(&c, from, to), found);
}

litryn_result litryn_general_edit_ends_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t at,
                                                 bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path path;
    const litryn_result r = litryn_general_path_of(&c, at, &path);
    size_t depth = r == LITRYN_OK && !path.overflow ? path.depth : 0;
    for (; depth > 1 && path.at[depth - 1].kind == SCOPE_INLINE &&
           blank_between(&c, at, path.at[depth - 1].close_start);
         --depth)
    {
        at = path.at[depth - 1].end;
    }
    size_t unused = 0;
    *out = depth && litryn_general_paragraph_right(&c, path.at[depth - 1].close_start, at, &unused);
    return r;
}

litryn_result litryn_general_edit_starts_item(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              const litryn_vector *free, bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source),
                               .free = free};
    scope_path path;
    const litryn_result r = litryn_general_path_of(&c, at, &path);
    for (size_t i = r == LITRYN_OK && !path.overflow ? path.depth : 0; i > 0 && !*out; --i)
    {
        const scope *s = &path.at[i - 1];
        at = before_free(&c, at);
        if ((s->kind != SCOPE_INLINE && !s->item) || !blank_between(&c, s->open_end, at))
        {
            break;
        }
        *out = s->item;
        at = s->start;
    }
    return r;
}
