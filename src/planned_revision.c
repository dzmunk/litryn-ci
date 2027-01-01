#include "planned_revision.h"
#include "source_internal.h"
#include "syntax_evidence.h"
#include "syntax_internal.h"
#include "token_store.h"
#include <string.h>

struct litryn_planned_revision
{
    litryn_allocator allocator;
    litryn_u64 revision;    /* What the edits are made on. */
    litryn_vector changes;  /* The edits, litryn_text_change. */
    litryn_vector inserted; /* Their new bytes, one's after the other's. */
    litryn_edit_problems problems;
    /* What the edits make; the tokens and the syntax none where they change no byte. */
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
    litryn_authored_update_measurement work;
    litryn_source_before before; /* The source while the revision stands at what they make. */
};

/* The tokens and the syntax made those of what the transition made of the source. */
static litryn_result syntax_update(const litryn_revision *now, const litryn_text_transition *t)
{
    const litryn_result r = litryn_token_stream_update(now->tokens, now->source, t);
    return r == LITRYN_OK ? litryn_syntax_tree_update(now->syntax, now->source, now->tokens, t) : r;
}

litryn_result litryn_revision_update(const litryn_revision *now, const litryn_text_transition *t,
                                     litryn_authored_result **out_authored,
                                     litryn_authored_sidecar **out_sidecar,
                                     litryn_authored_update_measurement *out_work,
                                     litryn_vector *reread)
{
    litryn_syntax_evidence *evidence = NULL;
    litryn_result r = litryn_token_stream_update(now->tokens, now->source, t);
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_update_evidenced(now->syntax, now->source, now->tokens, t,
                                                &evidence);
    }
    if (r == LITRYN_OK && reread)
    {
        r = litryn_syntax_evidence_reread(evidence, reread);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_update(now->authored, now->sidecar, now->source, now->syntax, now->id,
                                   t, evidence, out_authored, out_sidecar, out_work);
    }
    litryn_syntax_evidence_destroy(evidence);
    return r;
}

size_t litryn_revision_problems(const litryn_syntax_tree *syntax,
                                const litryn_authored_result *authored)
{
    return litryn_syntax_tree_diagnostic_count(syntax) +
           (authored ? litryn_authored_result_issue_total(authored) : 0);
}

static litryn_result source_problems(litryn_allocator allocator, const litryn_source *source,
                                     litryn_source_id id, size_t *out, litryn_syntax_tree **keep)
{
    const litryn_u64 revision = litryn_source_revision(source);
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_result r = litryn_token_stream_create(allocator, &tokens);
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &syntax) : r;
    r = r == LITRYN_OK ? litryn_token_stream_lex(tokens, source, revision) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_parse(syntax, source, tokens, revision) : r;
    r = r == LITRYN_OK ? litryn_authored_lower_full(allocator, source, syntax, id, &authored) : r;
    *out = r == LITRYN_OK ? litryn_revision_problems(syntax, authored) : 0;
    litryn_authored_result_destroy(authored);
    if (r == LITRYN_OK && keep)
    {
        *keep = syntax;
        syntax = NULL;
    }
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return r;
}

litryn_result litryn_source_problems(litryn_allocator allocator, const litryn_source *source,
                                     litryn_source_id id, size_t *out)
{
    return source_problems(allocator, source, id, out, NULL);
}

/* The innermost argument list holding the last byte kept before an edit. */
static size_t arguments_at(const litryn_syntax_tree *syntax, size_t at)
{
    size_t arguments = LITRYN_SYNTAX_NONE;
    for (size_t id = litryn_syntax_tree_root(syntax); id != LITRYN_SYNTAX_NONE;
         id = litryn_syntax_child_reaching(syntax, id, at))
    {
        litryn_syntax_node_info part;
        if (litryn_syntax_tree_node(syntax, id, &part) == LITRYN_OK &&
            part.kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            arguments = id;
        }
    }
    return arguments;
}

/* An argument list stopped at a missing ')' before the edit. Does it now
 * take text across that boundary? Its own spaces and comments alone are harmless. */
static bool arguments_take_text(const litryn_syntax_tree *before, const litryn_syntax_tree *after,
                                size_t was, size_t at)
{
    size_t id = arguments_at(before, was);
    litryn_syntax_node_info part;
    if (id == LITRYN_SYNTAX_NONE ||
        litryn_syntax_tree_node(before, litryn_syntax_last_child(before, id), &part) != LITRYN_OK ||
        part.kind != LITRYN_SYNTAX_MISSING || part.expected != LITRYN_SYNTAX_EXPECT_BYTE ||
        part.expected_byte != ')' || part.start != was)
    {
        return false;
    }
    id = arguments_at(after, at);
    if (id == LITRYN_SYNTAX_NONE || at == SIZE_MAX)
    {
        return false;
    }
    id = litryn_syntax_child_reaching(after, id, at + 1);
    while (id != LITRYN_SYNTAX_NONE && litryn_syntax_tree_node(after, id, &part) == LITRYN_OK)
    {
        if (part.kind != LITRYN_SYNTAX_TRIVIA && part.kind != LITRYN_SYNTAX_COMMENT &&
            part.kind != LITRYN_SYNTAX_MISSING)
        {
            return true;
        }
        if (litryn_syntax_tree_next_sibling(after, id, &id) != LITRYN_OK)
        {
            break;
        }
    }
    return false;
}

/* Each unedited gap ends at the same byte in both revisions. Earlier edits
 * may have moved that byte, including the end of an unfinished command. */
static bool extends_arguments(const litryn_syntax_tree *before, const litryn_syntax_tree *after,
                              const litryn_source_edit *edits, size_t count)
{
    if (!litryn_syntax_tree_diagnostic_count(before))
    {
        return false;
    }
    size_t prior = 0;
    size_t made = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t gap = edits[i].start - prior;
        made += gap;
        if (gap && arguments_take_text(before, after, edits[i].start, made))
        {
            return true;
        }
        prior = edits[i].start + edits[i].delete_length;
        made += edits[i].insert_length;
    }
    return false;
}

void litryn_planned_revision_destroy(litryn_planned_revision *p)
{
    if (p)
    {
        litryn_authored_sidecar_destroy(p->sidecar);
        litryn_authored_result_destroy(p->authored);
        litryn_syntax_tree_destroy(p->syntax);
        litryn_token_stream_destroy(p->tokens);
        litryn_vector_destroy(&p->inserted);
        litryn_vector_destroy(&p->changes);
        litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_planned_revision));
    }
}

/* The edits by their lengths alone, in `out`, which it makes. */
static litryn_result changes_make(litryn_allocator allocator, const litryn_source_edit *edits,
                                  size_t count, litryn_vector *out)
{
    litryn_result r = litryn_vector_init(out, allocator, sizeof(litryn_text_change),
                                         _Alignof(litryn_text_change));
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_text_change change = {edits[i].start, edits[i].delete_length,
                                           edits[i].insert_length};
        r = litryn_vector_append(out, &change, 1);
    }
    return r;
}

static litryn_result plan_create(litryn_allocator allocator, litryn_u64 revision,
                                 const litryn_source_edit *edits, size_t count,
                                 litryn_planned_revision **out)
{
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_planned_revision),
                                      _Alignof(litryn_planned_revision), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_planned_revision *p = memory;
    *p = (litryn_planned_revision){.allocator = allocator, .revision = revision};
    r = changes_make(allocator, edits, count, &p->changes);
    r = r == LITRYN_OK ? litryn_vector_init(&p->inserted, allocator, 1, 1) : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(&p->inserted, edits[i].insert, edits[i].insert_length);
    }
    if (r != LITRYN_OK)
    {
        litryn_planned_revision_destroy(p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

/* The tokens and the syntax as they are held apart, once: what the source reads as is updated in
 * place. */
static litryn_result plan_hold(litryn_planned_revision *p, const litryn_revision *now)
{
    litryn_result r = p->tokens ? LITRYN_OK : litryn_token_stream_hold(now->tokens, &p->tokens);
    return r == LITRYN_OK && !p->syntax ? litryn_syntax_tree_hold(now->syntax, &p->syntax) : r;
}

/* The source stands at the edits' revision: all that is read from it is updated. */
static litryn_result plan_read(litryn_planned_revision *p, const litryn_revision *now,
                               const litryn_text_transition *t)
{
    litryn_result r = plan_hold(p, now);
    r = r != LITRYN_OK  ? r
        : now->authored ? litryn_revision_update(now, t, &p->authored, &p->sidecar, &p->work, NULL)
                        : syntax_update(now, t);
    if (r == LITRYN_OK)
    {
        p->problems.after = litryn_revision_problems(now->syntax, p->authored);
    }
    return r;
}

void litryn_planned_revision_leave(litryn_planned_revision *p, const litryn_revision *now)
{
    if (p->syntax)
    {
        litryn_syntax_tree_exchange(now->syntax, p->syntax);
    }
    if (p->tokens)
    {
        litryn_token_stream_exchange(now->tokens, p->tokens);
    }
    litryn_source_take_back(now->source, &p->before);
}

litryn_result litryn_planned_revision_enter(litryn_allocator allocator, const litryn_revision *now,
                                            const litryn_source_edit *edits, size_t count,
                                            litryn_planned_revision **out)
{
    if (!now || !out || (count && !edits))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 revision = litryn_source_revision(now->source);
    const size_t length = litryn_source_length(now->source);
    litryn_source_before before;
    litryn_result r = litryn_source_try(now->source, revision, edits, count, &before);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_planned_revision *p = NULL;
    r = plan_create(allocator, revision, edits, count, &p);
    if (r != LITRYN_OK)
    {
        litryn_source_take_back(now->source, &before);
        return r;
    }
    const litryn_text_transition t = {revision,        litryn_source_revision(now->source),
                                      length,          litryn_source_length(now->source),
                                      p->changes.data, count};
    p->before = before;
    p->problems.before = litryn_revision_problems(now->syntax, now->authored);
    p->problems.after = p->problems.before;
    r = t.new_revision == revision ? LITRYN_OK : plan_read(p, now, &t);
    if (r != LITRYN_OK)
    {
        litryn_planned_revision_leave(p, now);
        litryn_planned_revision_destroy(p);
        return r;
    }
    p->problems.extends_arguments = extends_arguments(p->syntax, now->syntax, edits, count);
    *out = p;
    return LITRYN_OK;
}

litryn_result litryn_planned_revision_go_on(litryn_planned_revision *p, const litryn_revision *now,
                                            const litryn_source_edit *edits, size_t count)
{
    if (!p || !now || (count && !edits))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 revision = litryn_source_revision(now->source);
    const size_t length = litryn_source_length(now->source);
    litryn_vector changes;
    litryn_result r = changes_make(p->allocator, edits, count, &changes);
    r = r == LITRYN_OK ? litryn_source_try_on(now->source, revision, edits, count, &p->before) : r;
    const litryn_text_transition t = {revision,     litryn_source_revision(now->source),
                                      length,       litryn_source_length(now->source),
                                      changes.data, count};
    if (r == LITRYN_OK && t.new_revision != revision)
    {
        r = plan_hold(p, now);
        r = r == LITRYN_OK ? syntax_update(now, &t) : r;
    }
    litryn_vector_destroy(&changes);
    return r;
}

litryn_result litryn_planned_revision_make(litryn_allocator allocator, const litryn_revision *now,
                                           const litryn_source_edit *edits, size_t count,
                                           litryn_planned_revision **out)
{
    const litryn_result r = litryn_planned_revision_enter(allocator, now, edits, count, out);
    if (r == LITRYN_OK)
    {
        litryn_planned_revision_leave(*out, now);
    }
    return r;
}

litryn_edit_problems litryn_planned_revision_problems(const litryn_planned_revision *p)
{
    return p->problems;
}

const litryn_authored_result *litryn_planned_revision_authored(const litryn_planned_revision *p)
{
    return p->authored;
}

/* The last character of a step must still be prose. Its paragraph may begin or
 * end in the insertion, but every enclosing command and body must contain the
 * whole insertion. Read the path to that character in the already planned tree. */
static bool prose_end(const litryn_syntax_tree *syntax, size_t from, size_t to, size_t at)
{
    size_t owner = litryn_syntax_tree_root(syntax);
    while (owner != LITRYN_SYNTAX_NONE)
    {
        const size_t child = litryn_syntax_child_reaching(syntax, owner, at);
        litryn_syntax_node_info part;
        if (child == LITRYN_SYNTAX_NONE ||
            litryn_syntax_tree_node(syntax, child, &part) != LITRYN_OK || part.start >= at ||
            at - part.start > part.length)
        {
            return false;
        }
        if (part.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            return true;
        }
        if (part.kind != LITRYN_SYNTAX_PARAGRAPH &&
            (part.start > from || part.start + part.length < to))
        {
            return false;
        }
        owner = child;
    }
    return false;
}

bool litryn_planned_revision_text_ends(const litryn_planned_revision *p, const size_t *ends,
                                       size_t count)
{
    if (!p || !p->syntax || p->changes.length != 1 || !ends || !count)
    {
        return false;
    }
    const litryn_text_change *change = p->changes.data;
    const size_t from = change->old_start;
    const size_t length = change->new_length;
    const unsigned char *text = p->inserted.data;
    if (change->old_length || !length || length != p->inserted.length)
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const size_t end = ends[i];
        if (!end || end >= length || (i && end <= ends[i - 1]) || (text[end] & 0xC0u) == 0x80u ||
            !prose_end(p->syntax, from, from + length, from + end))
        {
            return false;
        }
    }
    return prose_end(p->syntax, from, from + length, from + length);
}

bool litryn_planned_revision_is(const litryn_planned_revision *p, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count)
{
    if (!p || p->revision != revision || p->changes.length != count)
    {
        return false;
    }
    const litryn_text_change *changes = p->changes.data;
    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (changes[i].old_start != edits[i].start ||
            changes[i].old_length != edits[i].delete_length ||
            changes[i].new_length != edits[i].insert_length ||
            (edits[i].insert_length && memcmp((const unsigned char *)p->inserted.data + at,
                                              edits[i].insert, edits[i].insert_length)))
        {
            return false;
        }
        at += edits[i].insert_length;
    }
    return p->tokens != NULL;
}

void litryn_planned_revision_take(litryn_planned_revision *p, const litryn_revision *now,
                                  litryn_authored_result **out_authored,
                                  litryn_authored_sidecar **out_sidecar,
                                  litryn_authored_update_measurement *out_work)
{
    litryn_token_stream_exchange(now->tokens, p->tokens);
    litryn_syntax_tree_exchange(now->syntax, p->syntax);
    *out_authored = p->authored;
    *out_sidecar = p->sidecar;
    *out_work = p->work;
    p->authored = NULL;
    p->sidecar = NULL;
}

litryn_result litryn_planned_problems(litryn_allocator allocator, const litryn_revision *now,
                                      const litryn_source_edit *edits, size_t count,
                                      litryn_edit_problems *out)
{
    litryn_source_before before;
    litryn_syntax_tree *old = NULL;
    litryn_syntax_tree *made = NULL;
    litryn_result r = source_problems(allocator, now->source, now->id, &out->before, &old);
    if (r == LITRYN_OK)
    {
        if (!litryn_syntax_tree_diagnostic_count(old))
        {
            litryn_syntax_tree_destroy(old);
            old = NULL;
        }
        r = litryn_source_try(now->source, litryn_source_revision(now->source), edits, count,
                              &before);
    }
    if (r == LITRYN_OK)
    {
        r = source_problems(allocator, now->source, now->id, &out->after, old ? &made : NULL);
        out->extends_arguments = r == LITRYN_OK && extends_arguments(old, made, edits, count);
        litryn_source_take_back(now->source, &before);
    }
    litryn_syntax_tree_destroy(made);
    litryn_syntax_tree_destroy(old);
    return r;
}
