#include "edit_general_internal.h"
#include "parser_cursor.h"

/* What the general edit answers about places of the source: what stands beside a caret or alone in
 * a paragraph, a line or a block, and what may go with it. */

/* Whether the text that `edit` writes ends with a comment: the first two hyphens on its last line
 * open one. */
static bool writes_note(const litryn_source_edit *edit)
{
    const unsigned char *const text = edit->insert;
    size_t at = edit->insert_length;
    while (at && text[at - 1] != '\n' && text[at - 1] != '\r')
    {
        --at;
    }
    while (at < edit->insert_length && (text[at] == ' ' || text[at] == '\t'))
    {
        ++at;
    }
    return edit->insert_length - at > 1 && text[at] == '-' && text[at + 1] == '-' &&
           litryn_parser_comment_before(at + 2 < edit->insert_length ? text[at + 2] : -1);
}

litryn_result litryn_general_edit_note_ending(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const litryn_source_edit *written, size_t at,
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
    const bool noted =
        written && written->insert_length
            ? writes_note(written)
            : at && litryn_general_comment_at(&c, at - 1, comment) && comment[1] == at;
    const bool ends =
        noted && byte_at(&c, at, &ending[0]) && (ending[0] == '\n' || ending[0] == '\r');
    (void)byte_at(&c, at + 1, &ending[1]);
    *length = !ends ? 0 : ending[0] == '\r' && ending[1] == '\n' ? 2 : 1;
    return LITRYN_OK;
}

/* The word written for `anchor:` in the options of the call `id`; 0 for none, and for one longer
 * than any that is read. */
static size_t anchor_word(const general_context *c, size_t id, char word[GENERAL_NAME])
{
    static const char name[] = "anchor";
    for (size_t options = first_child(c, id); options != LITRYN_SYNTAX_NONE;
         options = next_sibling(c, options))
    {
        litryn_syntax_node_info part;
        if (node(c, options, &part) != LITRYN_OK || part.kind != LITRYN_SYNTAX_ARGUMENTS)
        {
            continue;
        }
        for (size_t option = first_child(c, options); option != LITRYN_SYNTAX_NONE;
             option = next_sibling(c, option))
        {
            const size_t named =
                node(c, option, &part) == LITRYN_OK && part.kind == LITRYN_SYNTAX_BINDING
                    ? first_child(c, option)
                    : LITRYN_SYNTAX_NONE;
            if (named == LITRYN_SYNTAX_NONE || node(c, named, &part) != LITRYN_OK ||
                part.length != sizeof(name) - 1 ||
                litryn_source_copy(c->source, c->revision, part.start, part.length, word) !=
                    LITRYN_OK ||
                memcmp(word, name, sizeof(name) - 1))
            {
                continue;
            }
            for (size_t value = next_sibling(c, named); value != LITRYN_SYNTAX_NONE;
                 value = next_sibling(c, value))
            {
                if (node(c, value, &part) == LITRYN_OK && part.kind == LITRYN_SYNTAX_SYMBOL &&
                    part.length <= GENERAL_NAME &&
                    litryn_source_copy(c->source, c->revision, part.start, part.length, word) ==
                        LITRYN_OK)
                {
                    return part.length;
                }
            }
            return 0;
        }
    }
    return 0;
}

call_stand litryn_general_call_stand(const general_context *c, size_t id,
                                     const litryn_syntax_node_info *info)
{
    static const char *const apart[] = {"heading", "block",    "quote",    "title",    "author",
                                        "list",    "item",     "caption",  "table",    "row",
                                        "cell",    "equation", "verbatim", "contents", "endnotes",
                                        "break",   "blankline"};
    static const char *const figure[] = {"figure"};
    static const char *const skipped[] = {"page", "spread"};
    static const char *const off[] = {"above", "top", "bottom"};
    static const char *const no_room[] = {"outside", "inside", "free"};
    if (info->kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return CALL_IN_LINE;
    }
    char name[GENERAL_NAME];
    char word[GENERAL_NAME];
    const size_t n = litryn_general_command_name(c, id, name);
    if (name_is(name, n, apart, sizeof(apart) / sizeof(*apart)))
    {
        return CALL_APART;
    }
    if (name_is(name, n, skipped, sizeof(skipped) / sizeof(*skipped)))
    {
        return CALL_BESIDE;
    }
    const size_t w = anchor_word(c, id, word);
    if (w ? name_is(word, w, off, sizeof(off) / sizeof(*off)) : name_is(name, n, figure, 1))
    {
        return CALL_APART;
    }
    return name_is(word, w, no_room, sizeof(no_room) / sizeof(*no_room)) ? CALL_BESIDE
                                                                         : CALL_IN_LINE;
}

bool litryn_general_stands_free(const general_context *c, size_t id,
                                const litryn_syntax_node_info *info)
{
    static const char *const free[] = {"free"};
    char word[GENERAL_NAME];
    return info->kind == LITRYN_SYNTAX_CONSTRUCT &&
           name_is(word, anchor_word(c, id, word), free, 1);
}

bool litryn_general_paragraph_stop(const general_context *c, size_t id,
                                   const litryn_syntax_node_info *info)
{
    return info->kind == LITRYN_SYNTAX_BLANK_LINE || info->kind == LITRYN_SYNTAX_CELL_SEPARATOR ||
           info->kind == LITRYN_SYNTAX_TOKEN || info->kind == LITRYN_SYNTAX_MISSING ||
           litryn_general_call_stand(c, id, info) == CALL_APART;
}

/* The walk at the part `id`: the one of its own beside `at` where it is a paragraph or a call alone
 * on its lines. */
static void part_enter(const general_context *c, part_walk *w, size_t id, size_t at)
{
    w->id = id;
    w->holder = LITRYN_SYNTAX_NONE;
    bool found = id != LITRYN_SYNTAX_NONE && node(c, id, &w->info) == LITRYN_OK;
    if (found && (w->info.kind == LITRYN_SYNTAX_PARAGRAPH ||
                  w->info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT))
    {
        w->holder = id;
        w->id = child_reaching(c, id, at + w->after);
        found = w->id != LITRYN_SYNTAX_NONE && node(c, w->id, &w->info) == LITRYN_OK;
    }
    w->id = found ? w->id : LITRYN_SYNTAX_NONE;
}

part_walk litryn_general_part_beside(const general_context *c, size_t body, size_t at, bool after)
{
    part_walk w = {.after = after};
    part_enter(c, &w, child_reaching(c, body, at + after), at);
    return w;
}

void litryn_general_part_next(const general_context *c, part_walk *w)
{
    const size_t at = w->after ? w->info.start + w->info.length : w->info.start;
    size_t next =
        w->after ? next_sibling(c, w->id) : litryn_syntax_previous_sibling(c->syntax, w->id);
    if (next != LITRYN_SYNTAX_NONE && w->holder != LITRYN_SYNTAX_NONE)
    {
        w->id = node(c, next, &w->info) == LITRYN_OK ? next : LITRYN_SYNTAX_NONE;
        return;
    }
    if (w->holder != LITRYN_SYNTAX_NONE)
    {
        next = w->after ? next_sibling(c, w->holder)
                        : litryn_syntax_previous_sibling(c->syntax, w->holder);
    }
    part_enter(c, w, next, at);
}

size_t litryn_general_paragraph_edge(const general_context *c, size_t body, size_t at, bool after)
{
    size_t out = at;
    for (part_walk w = litryn_general_part_beside(c, body, at, after);
         w.id != LITRYN_SYNTAX_NONE && !litryn_general_paragraph_stop(c, w.id, &w.info);
         litryn_general_part_next(c, &w))
    {
        size_t from = w.info.start;
        size_t to = w.info.start + w.info.length;
        unsigned char b;
        if (w.info.kind == LITRYN_SYNTAX_SOFT_NEWLINE || w.info.kind == LITRYN_SYNTAX_TRIVIA ||
            w.info.kind == LITRYN_SYNTAX_COMMENT ||
            (!after && litryn_general_call_stand(c, w.id, &w.info) == CALL_BESIDE))
        {
            continue;
        }
        while (after && to > from && to > at && byte_at(c, to - 1, &b) && (b == ' ' || b == '\t'))
        {
            --to;
        }
        while (!after && from < to && from < at && byte_at(c, from, &b) && (b == ' ' || b == '\t'))
        {
            ++from;
        }
        if (from < to && (after ? to > out : from < out))
        {
            out = after ? to : from;
        }
    }
    return out;
}

size_t litryn_general_before_figure(const general_context *c, size_t body, size_t at, size_t to)
{
    static const char *const figure[] = {"figure"};
    char name[GENERAL_NAME];
    for (part_walk w = litryn_general_part_beside(c, body, at, true);
         w.id != LITRYN_SYNTAX_NONE && w.info.start < to; litryn_general_part_next(c, &w))
    {
        if (w.info.kind == LITRYN_SYNTAX_CONSTRUCT &&
            name_is(name, litryn_general_command_name(c, w.id, name), figure, 1))
        {
            return w.info.start;
        }
    }
    return to;
}

/* The calls lying whole in [from, to) below `id`, the outermost only, spaces and line breaks
 * (`\\tab`, `\\newline`) too: *count of them, the last's extent in [*start, *end). */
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
             info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT || info.kind == LITRYN_SYNTAX_SPACE ||
             info.kind == LITRYN_SYNTAX_NEWLINE))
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

/* Whether only blanks stand before `at` on its line, `opens` whether they do before `kept`, where
 * an edit among them ends. */
static bool line_opens(const general_context *c, size_t kept, size_t at, bool opens)
{
    unsigned char b = ' ';
    while (at > kept && byte_at(c, at - 1, &b) && (b == ' ' || b == '\t'))
    {
        --at;
    }
    return at == kept ? opens : b == '\n' || b == '\r';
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
        const bool opens = escaped && line_opens(&c, kept, at - 2, true);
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

/* `e` inserting `more` after what it inserts, both in `bytes`, which has room for them. */
static litryn_result insert_more(litryn_source_edit *e, const char *more, litryn_vector *bytes)
{
    const size_t at = bytes->length;
    litryn_result r = litryn_vector_append(bytes, e->insert, e->insert_length);
    r = r == LITRYN_OK ? litryn_vector_append(bytes, more, strlen(more)) : r;
    e->insert = (const unsigned char *)bytes->data + at;
    e->insert_length = bytes->length - at;
    return r;
}

/* Edit `k` leaves a comment that ends right before it the end of its line. */
static void comment_ends(const general_context *c, litryn_vector *edits, size_t k)
{
    litryn_source_edit *const e = (litryn_source_edit *)edits->data + k;
    size_t comment[2];
    unsigned char b[2] = {0, 0};
    if (!e->start || !litryn_general_comment_at(c, e->start - 1, comment) ||
        comment[1] != e->start || !edited_bytes(c, edits, k, b, 1) || b[0] == '\n' || b[0] == '\r')
    {
        return;
    }
    (void)byte_at(c, e->start, b);
    (void)byte_at(c, e->start + 1, b + 1);
    const size_t ending = b[0] == '\r' && b[1] == '\n' ? 2 : 1;
    if (ending <= e->delete_length)
    {
        e->start += ending;
        e->delete_length -= ending;
    }
}

/* Edit `e` leaves the comment at `at`, right after it on a line where something else would stand
 * before it, the line it started, else gives it one. */
static litryn_result comment_starts(const general_context *c, litryn_source_edit *e, size_t at,
                                    const char *eol, litryn_vector *bytes)
{
    unsigned char b[2] = {0, 0};
    while (at > e->start && byte_at(c, at - 1, b) && (b[0] == ' ' || b[0] == '\t'))
    {
        --at;
    }
    if (at == e->start || (b[0] != '\n' && b[0] != '\r'))
    {
        return insert_more(e, eol, bytes);
    }
    --at;
    at -= b[0] == '\n' && at > e->start && byte_at(c, at - 1, b) && b[0] == '\r';
    e->delete_length = at - e->start;
    return LITRYN_OK;
}

litryn_result litryn_general_edit_lines(const litryn_source *source, litryn_u64 revision,
                                        const litryn_syntax_tree *syntax, litryn_vector *edits,
                                        litryn_vector *bytes)
{
    if (!source || !syntax || !edits || !bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    const char *const eol = litryn_form_line_ending(source, revision);
    size_t room = bytes->length;
    for (size_t k = 0; k < edits->length; ++k)
    {
        room += ((const litryn_source_edit *)edits->data)[k].insert_length + strlen(eol);
    }
    r = r == LITRYN_OK ? litryn_vector_reserve(bytes, room) : r;
    size_t kept = 0;
    bool opens = true;
    for (size_t k = 0; r == LITRYN_OK && k < edits->length; ++k)
    {
        comment_ends(&c, edits, k);
        litryn_source_edit *const e = (litryn_source_edit *)edits->data + k;
        opens = line_opens(&c, kept, e->start, opens);
        for (size_t i = 0; i < e->insert_length; ++i)
        {
            const unsigned char b = ((const unsigned char *)e->insert)[i];
            opens = b == '\n' || b == '\r' || (opens && blank(b));
        }
        kept = e->start + e->delete_length;
        const size_t next = k + 1 < edits->length ? e[1].start : c.length;
        size_t comment[2];
        unsigned char b[3] = {0, 0, 0};
        size_t at = kept;
        while (at < next && byte_at(&c, at, b) && (b[0] == ' ' || b[0] == '\t'))
        {
            ++at;
        }
        if (at < next && litryn_general_comment_at(&c, at, comment))
        {
            /* One that stood behind something on its line is in code, and needs no line there. */
            if (!opens && line_opens(&c, 0, at, true))
            {
                r = comment_starts(&c, e, at, eol, bytes);
                kept = e->start + e->delete_length;
                opens = true;
            }
            continue;
        }
        /* Two hyphens and a blank first on a line of text would open a comment there. Those that
         * are first on one are a literal group's, whose opening writes their backslash
         * (litryn_prose_group_open). */
        const size_t after = at + 2;
        const bool dashes = opens && after <= next && byte_at(&c, at, b) &&
                            byte_at(&c, at + 1, b + 1) && b[0] == '-' && b[1] == '-' &&
                            !line_opens(&c, 0, at, true);
        const bool more = after < next
                              ? byte_at(&c, after, b + 2)
                              : k + 1 < edits->length && edited_bytes(&c, edits, k + 1, b + 2, 1);
        if (!dashes || (more && !blank(b[2])))
        {
            continue;
        }
        opens = false;
        const litryn_source_edit escape = {.start = at, .insert = "\\", .insert_length = 1};
        if (at == e->start)
        {
            r = insert_more(e, "\\", bytes);
            continue;
        }
        r = litryn_vector_append(edits, &escape, 1);
        if (r == LITRYN_OK)
        {
            litryn_source_edit *const list = edits->data;
            memmove(list + k + 2, list + k + 1, (edits->length - 2 - k) * sizeof(*list));
            list[++k] = escape;
            kept = at;
        }
    }
    return r;
}

/* The spaces and tabs that start the line `at` stands on in the body opening at `open`: none where
 * that line starts before the body. */
static span line_indent(const general_context *c, size_t open, size_t at)
{
    unsigned char x = 0;
    while (at > open && byte_at(c, at - 1, &x) && x != '\n' && x != '\r')
    {
        --at;
    }
    span out = {at, at};
    while (at > open && byte_at(c, out.end, &x) && (x == ' ' || x == '\t'))
    {
        ++out.end;
    }
    return out;
}

/* Where the command among the parts of `id` starts that `at` stands in, after its start; `at`
 * itself in none. */
static size_t call_round(const general_context *c, size_t id, size_t at)
{
    const size_t child = child_reaching(c, id, at + 1);
    litryn_syntax_node_info held;
    if (child == LITRYN_SYNTAX_NONE || node(c, child, &held) != LITRYN_OK || held.start >= at)
    {
        return at;
    }
    if (held.kind == LITRYN_SYNTAX_CONSTRUCT || is_wrapper(&held))
    {
        return held.start;
    }
    const bool parts =
        held.kind == LITRYN_SYNTAX_PARAGRAPH || held.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT;
    return parts ? call_round(c, child, at) : at;
}

span litryn_general_level_indent(const general_context *c, const scope_path *p, size_t level,
                                 size_t at)
{
    const scope *const held = &p->at[level - 1];
    at = level < p->depth && at <= p->at[level].end ? p->at[level].start : at;
    for (;;)
    {
        const span out = line_indent(c, held->open_end, at);
        const size_t start = call_round(c, held->body, out.start);
        if (start == out.start)
        {
            return out;
        }
        at = start; /* A command's own line, which `at` stands on, starts where the command does. */
    }
}

/* Whether two places stand in the same blocks, whatever inline scopes hold either. */
static bool same_blocks(const scope_path *a, const scope_path *b)
{
    size_t i = 0;
    size_t j = 0;
    for (;; ++i, ++j)
    {
        while (i < a->depth && (a->at[i].kind == SCOPE_INLINE || a->at[i].kind == SCOPE_LITERAL))
        {
            ++i;
        }
        while (j < b->depth && (b->at[j].kind == SCOPE_INLINE || b->at[j].kind == SCOPE_LITERAL))
        {
            ++j;
        }
        if (i == a->depth || j == b->depth)
        {
            return i == a->depth && j == b->depth;
        }
        if (a->at[i].node != b->at[j].node)
        {
            return false;
        }
    }
}

/* Whether the blocks of `b` may be those Enter gives the paragraph it parts from one in the blocks
 * of `a`: some of these, or another item or heading beside theirs. */
static bool parts_into(const scope_path *a, const scope_path *b)
{
    size_t i = 0;
    while (i < a->depth && i < b->depth && a->at[i].node == b->at[i].node)
    {
        ++i;
    }
    i += i < a->depth && i < b->depth &&
         ((a->at[i].item && b->at[i].item) || (a->at[i].single && b->at[i].single));
    while (i < b->depth && (b->at[i].kind == SCOPE_INLINE || b->at[i].kind == SCOPE_LITERAL))
    {
        ++i;
    }
    return i == b->depth;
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
    *same = same_blocks(&pa, &pb) && !blank_line_within(&c, a < b ? a : b, a < b ? b : a);
    return LITRYN_OK;
}

/* Past the spaces and tabs from `at`, up to `limit`. */
static size_t spaces_end(const general_context *c, size_t at, size_t limit)
{
    unsigned char x = 0;
    while (at < limit && byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return at;
}

/* What stands between the line ending at `first` and the line that starts at `last`: the blank
 * lines and the comments. */
typedef struct seam_gap
{
    size_t lines;  /* How many line endings, where nothing else stands there; else 0. */
    size_t ending; /* The last of them. */
    bool noted;    /* Whether a comment does. */
} seam_gap;

static seam_gap seam_between(const general_context *c, size_t first, size_t last)
{
    seam_gap gap = {.ending = last};
    unsigned char x = 0;
    size_t comment[2];
    for (size_t at = first; at < last && byte_at(c, at, &x); ++at)
    {
        gap.noted = litryn_general_comment_at(c, at, comment);
        if (gap.noted || !blank(x))
        {
            gap.lines = 0;
            break;
        }
        if (x == '\n' || x == '\r')
        {
            gap.ending = at;
            at += x == '\r' && byte_at(c, at + 1, &x) && x == '\n';
            ++gap.lines;
        }
    }
    return gap;
}

/* The spaces the text at `to` begins its line with, from `last`, past those that only set its line
 * in: all of them in an item or a cell whose text begins on its opener's line, which Enter never
 * parts into two paragraphs; else the indentation of the line the text before it, which ends at
 * `from` in `body` scopes of `pa`, stands on, and none where that is its opener's (not *own), where
 * Enter leaves a space so. */
static size_t past_indent(const general_context *c, const scope_path *pa, size_t body, size_t from,
                          size_t last, size_t to, bool *own)
{
    const scope *const s = &pa->at[body - 1];
    unsigned char x = 0;
    unsigned char y = 0;
    size_t comment[2];
    span line = litryn_general_level_indent(c, pa, body, from);
    *own = line.start > s->open_end;
    if (s->item || s->kind == SCOPE_CELL)
    {
        const size_t text = spaces_end(c, s->open_end, s->close_start);
        if (byte_at(c, text, &x) && x != '\n' && x != '\r' &&
            !litryn_general_comment_at(c, text, comment))
        {
            return to; /* Its text begins on its opener's line. */
        }
    }
    if (!*own)
    {
        return last;
    }
    while (last < to && line.start < line.end && byte_at(c, last, &x) &&
           byte_at(c, line.start, &y) && x == y)
    {
        ++last;
        ++line.start;
    }
    return last;
}

/* Whether `at` stands in the literal text of a listing or a formula. */
static litryn_result in_literal(const general_context *c, size_t at, bool *out)
{
    scope_path path;
    const litryn_result r = litryn_general_path_of(c, at, &path);
    const scope_kind kind =
        r == LITRYN_OK && path.depth ? path.at[path.depth - 1].kind : SCOPE_INLINE;
    *out = kind == SCOPE_LITERAL || kind == SCOPE_VERBATIM;
    return r;
}

/* What a join keeps of the white space between out->from and out->to: out->keep to out->kept, and
 * out->noted. */
static litryn_result seam_kept(const general_context *c, litryn_general_seam *out)
{
    const size_t from = out->from;
    const size_t to = out->to;
    scope_path pa;
    scope_path pb;
    litryn_result r = litryn_general_path_of(c, from, &pa);
    r = r == LITRYN_OK ? litryn_general_path_of(c, to, &pb) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool same = !pa.overflow && !pb.overflow && same_blocks(&pa, &pb);
    /* The first line ending after the first text, and where the second's line starts. */
    unsigned char x = 0;
    size_t first = from;
    while (first < to && byte_at(c, first, &x) && x != '\n' && x != '\r')
    {
        ++first;
    }
    /* The second with the commands that begin with it. */
    size_t second = to;
    for (size_t i = pb.depth;
         i && pb.at[i - 1].kind == SCOPE_INLINE && blank_between(c, pb.at[i - 1].open_end, second);
         --i)
    {
        second = pb.at[i - 1].start;
    }
    size_t last = second;
    while (last > first && byte_at(c, last - 1, &x) && x != '\n' && x != '\r')
    {
        --last;
    }
    size_t comment[2];
    const seam_gap gap = same ? seam_between(c, first, last) : (seam_gap){0};
    out->noted = gap.noted || (from && litryn_general_comment_at(c, from - 1, comment));
    if (out->noted)
    {
        out->keep = last;
        out->kept = to;
        return LITRYN_OK;
    }
    out->keep = from;
    out->kept = spaces_end(c, from, first);
    if (out->keep < out->kept)
    {
        return LITRYN_OK;
    }
    out->keep = line_start(c, first);
    out->kept = first;
    if (same && from < out->keep && out->keep < first)
    {
        return LITRYN_OK;
    }
    const size_t indent = spaces_end(c, last, second);
    if (gap.lines > 2)
    {
        out->keep = gap.ending;
        out->kept = indent;
        return LITRYN_OK;
    }
    size_t body = pa.depth;
    while (body && (pa.at[body - 1].kind == SCOPE_INLINE || pa.at[body - 1].kind == SCOPE_LITERAL))
    {
        --body;
    }
    bool own = false;
    const bool listed = pb.depth && pb.at[pb.depth - 1].kind == SCOPE_VERBATIM;
    out->keep = listed                 ? indent /* A listing's indentation is none of its text. */
                : first < last && body ? past_indent(c, &pa, body, from, last, indent, &own)
                                       : last;
    out->kept = indent;
    if (first < last && out->keep < out->kept &&
        (same || (own && indent == second && parts_into(&pa, &pb))))
    {
        return LITRYN_OK;
    }
    out->kept = to;
    out->keep = line_start(c, to);
    if (out->keep == to || (out->keep <= last && last != from))
    {
        out->keep = out->kept = from;
    }
    return LITRYN_OK;
}

/* The outermost call starting (`forward`) or ending at `at` within `id`; *alone, whether it stands
 * on lines of its own, *info then their extent, its indentation and its line's ending too. */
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
                    blank_between(c, held.start, info->start))
                {
                    info->start = held.start;
                    info->length = held.length;
                    *alone = true;
                }
                return r;
            }
        }
    }
    return LITRYN_OK;
}

/* Whether a line ends before what stands at `at`, a `\\newline` or a call on lines of its own: it
 * shows no space there. */
static bool line_breaks_at(const general_context *c, size_t at)
{
    static const char *const names[] = {"newline"};
    char name[GENERAL_NAME];
    scope_path path;
    if (litryn_general_path_of(c, at, &path) != LITRYN_OK || !path.depth)
    {
        return false;
    }
    const part_walk next = litryn_general_part_beside(c, path.at[path.depth - 1].body, at, true);
    return next.id != LITRYN_SYNTAX_NONE && next.info.start == at &&
           (name_is(name, litryn_general_command_name(c, next.id, name), names, 1) ||
            litryn_general_call_stand(c, next.id, &next.info) == CALL_APART);
}

/* Displayed maths on lines of its own that ends at the first text's end keeps its line: the second,
 * unless it is empty, goes on below it, set in as what stands there was. */
static litryn_result maths_line(const general_context *c, litryn_general_seam *out)
{
    static const char *const maths[] = {"equation"};
    char name[GENERAL_NAME];
    size_t call = LITRYN_SYNTAX_NONE;
    litryn_syntax_node_info info = {0};
    bool alone = false;
    scope_path in;
    litryn_result r =
        call_at(c, litryn_syntax_tree_root(c->syntax), out->from, false, &call, &info, &alone);
    r = r == LITRYN_OK ? litryn_general_path_of(c, out->to, &in) : r;
    if (r == LITRYN_OK && alone && !out->noted &&
        name_is(name, litryn_general_command_name(c, call, name), maths, 1) &&
        !(in.depth && blank_between(c, out->to, in.at[in.depth - 1].close_start)))
    {
        const size_t next = skip_blank(c, out->from, out->to);
        const seam_gap gap = seam_between(c, out->from, next);
        out->keep = gap.lines ? gap.ending : out->keep;
        out->kept = gap.lines ? next : out->kept;
    }
    return r;
}

litryn_result litryn_general_edit_seam(const litryn_source *source, litryn_u64 revision,
                                       const litryn_syntax_tree *syntax, size_t from, size_t to,
                                       bool forward, litryn_general_seam *out)
{
    if (!source || !syntax || !out || from > to || to > litryn_source_length(source))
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
    const size_t caret = forward ? from : to;
    bool literal[2] = {false, false};
    litryn_result r = in_literal(&c, from, &literal[0]);
    r = r == LITRYN_OK ? in_literal(&c, to, &literal[1]) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char x = 0;
    size_t ended = from;
    while (!literal[0] && ended && byte_at(&c, ended - 1, &x) && blank(x))
    {
        --ended;
    }
    /* An empty first text ends where it stands, the white space before it its body's. */
    scope_path path;
    r = ended < from ? litryn_general_path_of(&c, ended, &path) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    from = ended < from && path.depth && path.at[path.depth - 1].open_end == ended ? from : ended;
    to = literal[1] ? to : skip_blank(&c, to, c.length);
    /* The caret's own side goes no further than its paragraph, which a blank line ends. */
    if (seam_between(&c, forward ? from : caret, forward ? caret : to).lines > 1)
    {
        *(forward ? &from : &to) = caret;
    }
    *out = (litryn_general_seam){
        .from = from, .to = to, .caret = from, .affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    r = seam_kept(&c, out);
    r = r == LITRYN_OK ? maths_line(&c, out) : r;
    if (r == LITRYN_OK && out->noted && !forward)
    {
        out->caret = to;
        out->affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    else if (r == LITRYN_OK && (forward || (out->keep < out->kept && !line_breaks_at(&c, to))))
    {
        /* An object alone on its line has its places at that line's start and after its ending. */
        size_t call = LITRYN_SYNTAX_NONE;
        litryn_syntax_node_info info = {0};
        bool alone = false;
        r = call_at(&c, litryn_syntax_tree_root(syntax), forward ? from : to, !forward, &call,
                    &info, &alone);
        const size_t line = line_start(&c, to);
        out->caret = forward ? from : alone && line < out->kept ? line : out->kept;
        out->affinity = forward && alone ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    return r;
}

/* The call written at `at`, *call, LITRYN_SYNTAX_NONE for none. */
static litryn_result call_written(const litryn_source *source, litryn_u64 revision,
                                  const litryn_syntax_tree *syntax, size_t at, general_context *c,
                                  size_t *call, litryn_syntax_node_info *info)
{
    *call = LITRYN_SYNTAX_NONE;
    if (!source || !syntax || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool alone = false;
    litryn_result r = litryn_general_context_of(source, revision, syntax, c);
    r = r == LITRYN_OK ? call_at(c, litryn_syntax_tree_root(syntax), at, true, call, info, &alone)
                       : r;
    return r == LITRYN_OK && *call != LITRYN_SYNTAX_NONE ? node(c, *call, info) : r;
}

litryn_result litryn_general_edit_call_body(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t at,
                                            size_t body[2], bool *found)
{
    if (!body || !found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    general_context c;
    size_t call;
    litryn_syntax_node_info info = {0};
    scope s;
    const litryn_result r = call_written(source, revision, syntax, at, &c, &call, &info);
    *found = r == LITRYN_OK && call != LITRYN_SYNTAX_NONE &&
             litryn_general_scope_of(&c, call, &info, &s);
    if (*found)
    {
        body[0] = s.open_end;
        body[1] = s.close_start;
    }
    return r;
}

litryn_result litryn_general_edit_in_text(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, size_t at, bool *out)
{
    general_context c;
    size_t call;
    litryn_syntax_node_info info = {0};
    const litryn_result r = call_written(source, revision, syntax, at, &c, &call, &info);
    *out = r == LITRYN_OK &&
           (call == LITRYN_SYNTAX_NONE || litryn_general_call_stand(&c, call, &info) != CALL_APART);
    return r;
}

litryn_result litryn_general_edit_margin_note(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              size_t caret, bool *out)
{
    static const char *const margins[] = {"outside", "inside"};
    general_context c;
    size_t call;
    litryn_syntax_node_info info = {0};
    char word[GENERAL_NAME];
    const litryn_result r = call_written(source, revision, syntax, at, &c, &call, &info);
    *out = r == LITRYN_OK && call != LITRYN_SYNTAX_NONE &&
           name_is(word, anchor_word(&c, call, word), margins, 2);
    unsigned char b = 0;
    const size_t to = caret > at ? caret : at;
    for (size_t i = caret > at ? info.start + info.length : caret; *out && i < to; ++i)
    {
        *out = byte_at(&c, i, &b) && b != '\n' && b != '\r';
    }
    return r;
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
                                            size_t to, bool before, size_t *start, size_t *end,
                                            bool *edge, bool *found)
{
    if (!source || !syntax || !start || !end || !edge || !found || from > to ||
        to > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *edge = *found = false;
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const general_context c = {.source = source,
                               .revision = revision,
                               .syntax = syntax,
                               .length = litryn_source_length(source)};
    scope_path p;
    litryn_result r = litryn_general_path_of(&c, before ? to : from, &p);
    size_t level = r == LITRYN_OK && !p.overflow ? p.depth : 0;
    while (level && p.at[level - 1].kind != SCOPE_CELL && !p.at[level - 1].caption)
    {
        --level;
    }
    const scope *const own = level ? &p.at[level - 1] : NULL;
    if (own && (before ? from < own->open_end : to > own->close_start))
    {
        *edge = true;
        from = before ? own->open_end : from;
        to = before ? to : own->close_start;
    }
    size_t count = 0;
    size_t call = LITRYN_SYNTAX_NONE;
    r = r == LITRYN_OK
            ? calls_within(&c, litryn_syntax_tree_root(syntax), from, to, &count, start, end, &call)
            : r;
    if (r != LITRYN_OK || *edge)
    {
        *found = r == LITRYN_OK && count == 1;
        return r;
    }
    bool prose = false;
    if (r == LITRYN_OK && count == 1)
    {
        r = holds_prose(&c, call, &prose);
    }
    *found = r == LITRYN_OK && count == 1 && !prose && !litryn_general_inline_call(&c, call) &&
             blank_between(&c, from, *start) && blank_between(&c, *end, to);
    return r;
}

litryn_result litryn_general_past_marker(const general_context *c, size_t at, size_t *past)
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
    if (named == LITRYN_OK && !prose && info.start == own.start &&
        name_is(name, n, apart_names, sizeof(apart_names) / sizeof(*apart_names)))
    {
        *start = info.start;
        *end = info.start + info.length;
        *call_end = own.start + own.length;
        *found = true;
    }
    return named;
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
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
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
        r = litryn_general_past_marker(&c, at, &past);
        if (r != LITRYN_OK || past != at)
        {
            return r;
        }
    }
    return apart_at(&c, edge, forward, start, end, call_end, found);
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

litryn_result litryn_general_edit_in_caption(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at, bool *out)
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
    for (size_t i = 0; r == LITRYN_OK && i < path.depth; ++i)
    {
        *out = *out || path.at[i].caption;
    }
    return r;
}

litryn_result litryn_general_edit_inline_round(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t at,
                                               size_t *start, size_t *end)
{
    if (!source || !syntax || !start || !end || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *start = *end = at;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    for (size_t k = r == LITRYN_OK && !path.overflow ? path.depth : 0;
         k && (path.at[k - 1].kind == SCOPE_INLINE || path.at[k - 1].kind == SCOPE_LITERAL); --k)
    {
        *start = path.at[k - 1].start;
        *end = path.at[k - 1].end;
    }
    return r;
}

litryn_result litryn_general_edit_marker_beside(const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t at,
                                                bool after, size_t *start, size_t *end)
{
    if (!source || !syntax || !start || !end || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *start = *end = at;
    general_context c;
    scope_path path;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    size_t depth = r == LITRYN_OK && !path.overflow ? path.depth : 0;
    const scope *in = depth ? &path.at[depth - 1] : NULL;
    size_t from = at;
    for (;
         depth && (in->kind == SCOPE_INLINE || in->kind == SCOPE_LITERAL) &&
         (after ? blank_between(&c, from, in->close_start) : blank_between(&c, in->open_end, from));
         --depth, --in)
    {
        from = after ? in->end : in->start;
    }
    if (!depth)
    {
        return r;
    }
    for (part_walk w = litryn_general_part_beside(&c, in->body, from, after);
         w.id != LITRYN_SYNTAX_NONE; litryn_general_part_next(&c, &w))
    {
        const size_t first = w.info.start;
        const size_t last = first + w.info.length;
        size_t past;
        r = litryn_general_past_marker(&c, first, &past);
        if (r != LITRYN_OK || past != first)
        {
            *start = r == LITRYN_OK ? first : at;
            *end = r == LITRYN_OK ? skip_blank(&c, past, in->close_start) : at;
            if (r == LITRYN_OK && *end == in->close_start)
            {
                *end = past;
                while (*start > in->open_end && blank_between(&c, *start - 1, *start))
                {
                    --*start;
                }
            }
            return r;
        }
        if (litryn_general_call_stand(&c, w.id, &w.info) != CALL_BESIDE &&
            !blank_between(&c, after && first < from ? from : first,
                           !after && last > from ? from : last))
        {
            return r;
        }
    }
    return r;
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
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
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
    r = r == LITRYN_OK ? litryn_general_past_marker(&c, at, &past) : r;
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

litryn_result litryn_general_vacant_line(const general_context *c, const scope *body, size_t at,
                                         bool shapes, size_t *place, bool *own)
{
    *place = at;
    *own = false;
    const bool blank = blank_between(c, body->open_end, body->close_start);
    if (body->literal || (!blank && (!shapes || !blank_between(c, at, body->close_start))))
    {
        return LITRYN_OK;
    }
    unsigned char ending = 0;
    if (!blank && byte_at(c, at - 1, &ending) && (ending == '\n' || ending == '\r'))
    {
        *own = true; /* The line below the comments the body holds. */
        return LITRYN_OK;
    }
    char name[GENERAL_NAME];
    const size_t n = litryn_general_command_name(c, body->node, name);
    static const char *const flows[] = {"paginate"};
    size_t line;
    const litryn_result r = litryn_form_vacant_line(
        c->source, c->revision, blank ? body->open_end : at, body->close_start, &line, own);
    *own |= name_is(name, n, flows, 1);
    *place = *own ? line : at;
    return r;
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
    return litryn_general_vacant_line(&c, &path.at[path.depth - 1], at, shapes, place, own);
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
             * its caption, a link that is a problem and not shown): an object or a field goes
             * whole, and a note with its mark. */
            static const char *const notes[] = {"footnote", "endnote"};
            char name[GENERAL_NAME];
            r = name_is(name, litryn_general_command_name(c, child, name), notes, 2)
                    ? LITRYN_OK
                    : holds_prose(c, child, out);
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
    litryn_result r = held_call_within(&c, litryn_syntax_tree_root(syntax), start, end,
                                       blank_line_within(&c, from, to), found);
    /* A figure is one to the heading or the caption the text after it would join. */
    scope_path path;
    r = r == LITRYN_OK && free && free->length ? litryn_general_path_of(&c, from, &path) : r;
    if (r != LITRYN_OK || !free || !free->length || path.overflow)
    {
        return r;
    }
    size_t depth = path.depth;
    while (depth && path.at[depth - 1].kind == SCOPE_INLINE)
    {
        --depth;
    }
    const litryn_authored_origin *const own = free->data;
    const bool words = depth && (path.at[depth - 1].single || path.at[depth - 1].caption);
    for (size_t i = 0; r == LITRYN_OK && words && !*found && i < free->length; ++i)
    {
        static const char *const figure[] = {"figure"};
        char name[GENERAL_NAME];
        size_t call = LITRYN_SYNTAX_NONE;
        litryn_syntax_node_info info;
        bool alone;
        r = own[i].start < from || own[i].start >= to
                ? LITRYN_OK
                : call_at(&c, litryn_syntax_tree_root(syntax), own[i].start, true, &call, &info,
                          &alone);
        *found = r == LITRYN_OK && call != LITRYN_SYNTAX_NONE &&
                 name_is(name, litryn_general_command_name(&c, call, name), figure, 1);
    }
    return r;
}

litryn_result litryn_general_edit_code_at(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, size_t at,
                                          litryn_general_code *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_general_code){LITRYN_GENERAL_CODE_NONE, 0, 0};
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
    const scope *const s = r == LITRYN_OK && path.depth ? &path.at[path.depth - 1] : NULL;
    if (s && !s->maths && (s->kind == SCOPE_VERBATIM || s->kind == SCOPE_LITERAL))
    {
        out->kind =
            s->kind == SCOPE_VERBATIM ? LITRYN_GENERAL_CODE_LISTING : LITRYN_GENERAL_CODE_IN_LINE;
        litryn_general_payload(&c, s, &out->start, &out->end);
    }
    return r;
}

litryn_result litryn_general_edit_vacant_item(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              bool *out)
{
    if (!source || !syntax || !out || at > litryn_source_length(source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = false;
    general_context c;
    litryn_result r = litryn_general_context_of(source, revision, syntax, &c);
    size_t past = at;
    scope_path path;
    r = r == LITRYN_OK ? litryn_general_past_marker(&c, at, &past) : r;
    r = r == LITRYN_OK ? litryn_general_path_of(&c, at, &path) : r;
    if (r != LITRYN_OK || past == at || path.overflow || path.depth < 2)
    {
        return r;
    }
    const scope *const item = &path.at[path.depth - 1];
    if (!item->item || !blank_between(&c, item->open_end, at) ||
        blank_between(&c, past, item->close_start))
    {
        return LITRYN_OK;
    }
    for (part_walk w =
             litryn_general_part_beside(&c, path.at[path.depth - 2].body, item->start, false);
         w.id != LITRYN_SYNTAX_NONE && !*out; litryn_general_part_next(&c, &w))
    {
        *out = w.info.kind == LITRYN_SYNTAX_CONSTRUCT;
    }
    return LITRYN_OK;
}
