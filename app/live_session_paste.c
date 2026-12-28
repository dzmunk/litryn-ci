/* Copied source (EDITING "Copied source"): what a copy of a selection carries beside its plain
 * text, and a paste of it. What a clipboard holds only proposes: each thing it names is checked
 * against this document before anything is written, no Lua reaches the document by it, and what
 * the document cannot take is left to the paste's plain text, with the reason. */
#include "authored_edit.h"
#include "document_evaluate.h"
#include "edit_fragment.h"
#include "edit_general.h"
#include "forward_targets.h"
#include "library.h"
#include "live_session_internal.h"
#include "live_session_opened.h"
#include "publishing.h"
#include "semantic_index.h"
#include "source_edits.h"
#include "source_trial.h"

#include <stdio.h>
#include <string.h>

static litryn_u64 copied_hash(const void *bytes, size_t length)
{
    const unsigned char *const at = bytes;
    litryn_u64 hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; ++i)
    {
        hash = (hash ^ at[i]) * UINT64_C(0x100000001b3);
    }
    return hash;
}

void litryn_live_copied_keep(litryn_live_session *s, const native_selection *copied, bool source,
                             const void *bytes, size_t length)
{
    litryn_live_copied *const c = &s->copied;
    if (c->revision != s->state.revision || c->left != SIZE_MAX ||
        c->start != copied->source.start || c->length != copied->source.length)
    {
        *c = (litryn_live_copied){.revision = s->state.revision,
                                  .start = copied->source.start,
                                  .length = copied->source.length,
                                  .left = SIZE_MAX};
    }
    c->lengths[source] = length;
    c->hashes[source] = copied_hash(bytes, length);
}

void litryn_live_copied_deleted(litryn_live_session *s, litryn_u64 revision)
{
    litryn_live_copied *const c = &s->copied;
    if (c->length && c->revision == revision && c->left == SIZE_MAX &&
        c->start == s->before.start && c->length == s->before.length)
    {
        c->revision = s->state.revision;
        c->left = s->post.start;
    }
}

bool litryn_live_copied_back(litryn_live_session *s, litryn_live_edit_target id, size_t start,
                             size_t length, const void *text, size_t text_length,
                             const void *source, size_t source_length)
{
    const litryn_live_copied *const c = &s->copied;
    const void *const pasted[2] = {text, source};
    const size_t lengths[2] = {text_length, source_length};
    bool same = c->revision == s->state.revision && c->left != SIZE_MAX && c->start == start &&
                c->length == length && id.anchor == id.focus;
    for (size_t i = 0; i < 2; ++i)
    {
        same = same && lengths[i] == c->lengths[i] &&
               (!lengths[i] || copied_hash(pasted[i], lengths[i]) == c->hashes[i]);
    }
    native_selection caret;
    return same && litryn_live_selection_get(s, id, &caret) == LITRYN_OK &&
           caret.source.start == c->left;
}

/* A paste as it is read: the fragment sent, and that without the ids the document has. */
typedef struct proposal
{
    litryn_live_session *s;
    litryn_fragment *sent;
    litryn_fragment *kept;
    litryn_fragment *next; /* A revised proposal. It must pass every check afresh. */
    bool copied; /* Only a copy can change to fit. Insert writes exactly the call it proposes. */
    bool lines;
    litryn_vector dropped; /* litryn_fragment_name: the ids left out, in order. */
    size_t from, to;       /* The bytes it replaces. */
    const void *text;      /* What it says in plain text. */
    size_t text_length;
    litryn_general_paste_place place;
    litryn_live_insert_place where; /* Where it goes: a paste into the line. */
    size_t outer;                   /* A block: how many bodies that might hold it are passed, */
    bool left;                      /* and whether one more is left. */
    litryn_live_paste *report;
} proposal;

/* Leaves the paste to its plain text: `why`, and what of the fragment sent is the reason. */
static litryn_result decline(proposal *p, litryn_live_paste_reason why, size_t start, size_t length)
{
    p->report->reason = why;
    p->report->start = length ? litryn_fragment_read_from(p->sent, start) : 0;
    p->report->length =
        length ? litryn_fragment_read_from(p->sent, start + length) - p->report->start : 0;
    return LITRYN_OK;
}

static const litryn_fragment *fragment_of(const proposal *p)
{
    return p->kept ? p->kept : p->sent;
}

/* An offset in the kept fragment as one in the fragment sent. */
static size_t sent_offset(const proposal *p, size_t at)
{
    const litryn_fragment_name *id = p->dropped.data;
    for (size_t i = 0; p->kept && i < p->dropped.length && id[i].option_start <= at; ++i)
    {
        at += id[i].option_end - id[i].option_start;
    }
    return at;
}

/* Marks which of a fragment's ids and targets `source` has an element of, but one in [from, to),
 * which the paste takes away. */
static litryn_result mark_held(litryn_allocator allocator, const litryn_source *source,
                               const litryn_syntax_tree *syntax, size_t from, size_t to,
                               const unsigned char *bytes, const litryn_fragment_name *names,
                               size_t count, bool *held)
{
    litryn_vector own = {0};
    litryn_result r = litryn_vector_init(&own, allocator, sizeof(litryn_fragment_name),
                                         _Alignof(litryn_fragment_name));
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, allocator);
    r = r == LITRYN_OK ? litryn_source_names(source, syntax, &own) : r;
    const litryn_fragment_name *id = own.data;
    for (size_t i = 0; r == LITRYN_OK && i < own.length; ++i)
    {
        const bool gone = from < to && id[i].call_start >= from && id[i].call_end <= to;
        bool read = false;
        for (size_t k = 0; r == LITRYN_OK && id[i].kind == LITRYN_FRAGMENT_ID && k < count; ++k)
        {
            if (held[k] || names[k].length != id[i].length ||
                (names[k].kind == LITRYN_FRAGMENT_ID ? gone
                                                     : names[k].kind != LITRYN_FRAGMENT_TARGET))
            {
                continue;
            }
            if (!read)
            {
                char *out = NULL;
                spelled.length = 0;
                r = litryn_spelling_extend(&spelled, id[i].length, &out);
                r = r == LITRYN_OK ? litryn_source_copy(source, litryn_source_revision(source),
                                                        id[i].start, id[i].length, out)
                                   : r;
                read = true;
            }
            held[k] =
                r == LITRYN_OK && !memcmp(spelled.bytes, bytes + names[k].start, id[i].length);
        }
    }
    litryn_spelling_destroy(&spelled);
    litryn_vector_destroy(&own);
    return r;
}

/* The ids the document has are left out of the copy, so a reference still reaches the one that
 * was there; a target neither has declines the paste. */
static litryn_result check_ids(proposal *p)
{
    litryn_live_session *s = p->s;
    size_t count = 0;
    size_t length = 0;
    const litryn_fragment_name *names = litryn_fragment_names(p->sent, &count);
    const unsigned char *bytes = litryn_fragment_bytes(p->sent, &length);
    bool any = false;
    for (size_t i = 0; i < count && !any; ++i)
    {
        any = names[i].kind == LITRYN_FRAGMENT_ID || names[i].kind == LITRYN_FRAGMENT_TARGET;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    bool *held = NULL;
    litryn_result r = litryn_allocate(s->allocator, count, _Alignof(bool), (void **)&held);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(held, 0, count);
    r = mark_held(s->allocator, s->source, s->syntax, p->from, p->to, bytes, names, count, held);
    for (size_t m = 0; r == LITRYN_OK && m < litryn_library_bank_count(s->libraries); ++m)
    {
        const char *path = NULL;
        const litryn_library_module *module = NULL;
        r = litryn_library_bank_at(s->libraries, m, &path, &module);
        const litryn_library_view v =
            r == LITRYN_OK ? litryn_library_module_view(module) : (litryn_library_view){0};
        r = v.source && v.syntax
                ? mark_held(s->allocator, v.source, v.syntax, 0, 0, bytes, names, count, held)
                : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (names[i].kind == LITRYN_FRAGMENT_ID && held[i])
        {
            r = litryn_vector_append(&p->dropped, &names[i], 1);
        }
        for (size_t k = 0; names[i].kind == LITRYN_FRAGMENT_TARGET && !held[i] && k < count; ++k)
        {
            held[i] = names[k].kind == LITRYN_FRAGMENT_ID && names[k].length == names[i].length &&
                      !memcmp(bytes + names[k].start, bytes + names[i].start, names[i].length);
        }
        if (r == LITRYN_OK && names[i].kind == LITRYN_FRAGMENT_TARGET && !held[i] &&
            !p->report->reason)
        {
            r = decline(p, LITRYN_LIVE_PASTE_TARGET, names[i].start, names[i].length);
        }
    }
    if (r == LITRYN_OK && p->dropped.length && !p->report->reason)
    {
        r = litryn_fragment_without(p->sent, p->dropped.data, p->dropped.length, &p->kept);
        if (r == LITRYN_OK && !p->kept)
        {
            r = decline(p, LITRYN_LIVE_PASTE_DAMAGED, 0, 0);
        }
    }
    litryn_deallocate(s->allocator, held, count, _Alignof(bool));
    return r;
}

/* A name a walk through the declarations reached: its bytes at `start` of the walk's. */
typedef struct reached_name
{
    size_t start, length;
} reached_name;

static litryn_result reach(litryn_vector *text, litryn_vector *list, const litryn_source *source,
                           size_t start, const void *bytes, size_t length)
{
    const reached_name name = {text->length, length};
    litryn_result r = litryn_vector_reserve(text, text->length + length);
    unsigned char *at = r == LITRYN_OK ? (unsigned char *)text->data + text->length : NULL;
    if (r == LITRYN_OK && source)
    {
        r = litryn_source_copy(source, litryn_source_revision(source), start, length, at);
    }
    else if (r == LITRYN_OK)
    {
        memcpy(at, bytes, length);
    }
    const reached_name *met = list->data;
    for (size_t i = 0; r == LITRYN_OK && i < list->length; ++i)
    {
        if (met[i].length == length && !memcmp((const char *)text->data + met[i].start, at, length))
        {
            return LITRYN_OK;
        }
    }
    text->length += r == LITRYN_OK ? length : 0;
    return r == LITRYN_OK ? litryn_vector_append(list, &name, 1) : r;
}

/* Whether the document, a file of its book or a library it holds declares the command or artwork
 * `name`, and whether calling it runs Lua: its own, or that of a command its declaration calls. A
 * library's name is looked up in every library, whichever a \\use calls so: a call the check
 * takes for one that runs Lua is only pasted as plain text. */
static litryn_result call_runs_lua(litryn_live_session *s, const void *name, size_t length,
                                   litryn_source_declared *out)
{
    *out = (litryn_source_declared){0};
    litryn_vector text = {0};
    litryn_vector list = {0};
    litryn_vector met = {0};
    litryn_result r = litryn_vector_init(&text, s->allocator, 1, 1);
    r = r == LITRYN_OK
            ? litryn_vector_init(&list, s->allocator, sizeof(reached_name), _Alignof(reached_name))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&met, s->allocator, sizeof(litryn_fragment_name),
                                            _Alignof(litryn_fragment_name))
                       : r;
    r = r == LITRYN_OK ? reach(&text, &list, NULL, 0, name, length) : r;
    for (size_t i = 0; r == LITRYN_OK && i < list.length && !out->lua; ++i)
    {
        reached_name at = ((const reached_name *)list.data)[i];
        const unsigned char *bytes = (const unsigned char *)text.data + at.start;
        const unsigned char *dot = memchr(bytes, '.', at.length);
        const size_t qualifier = dot ? (size_t)(dot - bytes) + 1 : 0;
        bool declared = false;
        for (size_t m = 0; r == LITRYN_OK && m <= litryn_library_bank_count(s->libraries); ++m)
        {
            const char *path = NULL;
            const litryn_library_module *module = NULL;
            litryn_library_view v = {.source = s->source, .syntax = s->syntax};
            if (m)
            {
                r = litryn_library_bank_at(s->libraries, m - 1, &path, &module);
                v = r == LITRYN_OK ? litryn_library_module_view(module) : (litryn_library_view){0};
            }
            if (!v.source || !v.syntax || (!m && qualifier) || (m == 1 && declared && !qualifier))
            {
                if (m == 1 && declared && !qualifier)
                {
                    break; /* This file's own declaration is the one the name reaches. */
                }
                continue;
            }
            litryn_source_declared here;
            litryn_vector_clear(&met);
            r = r == LITRYN_OK ? litryn_source_declared_as(v.source, v.syntax,
                                                           (const unsigned char *)text.data +
                                                               at.start + qualifier,
                                                           at.length - qualifier, &here, &met)
                               : r;
            if (r != LITRYN_OK)
            {
                break;
            }
            declared = declared || here.declared;
            out->lua = out->lua || here.lua;
            const litryn_fragment_name *called = met.data;
            for (size_t k = 0; r == LITRYN_OK && k < met.length; ++k)
            {
                r = called[k].kind == LITRYN_FRAGMENT_CALL
                        ? reach(&text, &list, v.source, called[k].start, NULL, called[k].length)
                        : r;
            }
        }
        out->declared = i ? out->declared : declared;
    }
    litryn_vector_destroy(&met);
    litryn_vector_destroy(&list);
    litryn_vector_destroy(&text);
    return r;
}

/* Whether an address is one a reader's browser would run as a script. Its scheme is read as
 * written: one spelled otherwise than an address spells it is taken for one. */
static bool runs_script(const unsigned char *address, size_t length)
{
    static const char *const schemes[] = {"javascript", "vbscript", "data"};
    size_t n = 0;
    while (n < length && address[n] != ':')
    {
        const unsigned char c = address[n] | 32;
        if ((c < 'a' || c > 'z') && (address[n] < '0' || address[n] > '9') && address[n] != '+' &&
            address[n] != '-' && address[n] != '.')
        {
            return true;
        }
        ++n;
    }
    for (size_t i = 0; i < sizeof(schemes) / sizeof(*schemes); ++i)
    {
        bool same = strlen(schemes[i]) == n;
        for (size_t k = 0; same && k < n; ++k)
        {
            same = (address[k] | 32) == schemes[i][k];
        }
        if (same)
        {
            return true;
        }
    }
    return false;
}

/* What the source may name at all: no declaration and no Lua, a file and a command this document
 * holds, no command that runs Lua (its grant says nothing of a clipboard's arguments, SCRIPTING
 * "Trust") and no address that runs a script. */
static litryn_result check_names(proposal *p)
{
    size_t count = 0;
    size_t length = 0;
    const litryn_fragment_name *names = litryn_fragment_names(p->sent, &count);
    const unsigned char *bytes = litryn_fragment_bytes(p->sent, &length);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count && !p->report->reason; ++i)
    {
        const unsigned char *name = bytes + names[i].start;
        litryn_live_paste_reason why = LITRYN_LIVE_PASTE_NONE;
        if (names[i].kind == LITRYN_FRAGMENT_DECLARATION)
        {
            why = LITRYN_LIVE_PASTE_DECLARATION;
        }
        else if (names[i].kind == LITRYN_FRAGMENT_LUA)
        {
            why = LITRYN_LIVE_PASTE_LUA;
        }
        else if (names[i].kind == LITRYN_FRAGMENT_ADDRESS)
        {
            why = runs_script(name, names[i].length) ? LITRYN_LIVE_PASTE_ADDRESS : why;
        }
        else if (names[i].kind == LITRYN_FRAGMENT_FILE)
        {
            bool held = false;
            if (litryn_resource_path_valid(name, names[i].length))
            {
                litryn_spelling path;
                litryn_spelling_init(&path, p->s->allocator);
                char *out = NULL;
                r = litryn_spelling_extend(&path, names[i].length, &out);
                litryn_library_asset asset;
                if (r == LITRYN_OK)
                {
                    memcpy(out, name, names[i].length);
                    held = litryn_library_bank_asset(p->s->libraries, path.bytes, &asset);
                }
                litryn_spelling_destroy(&path);
            }
            why = held ? why : LITRYN_LIVE_PASTE_FILE;
        }
        else if (names[i].kind == LITRYN_FRAGMENT_CALL)
        {
            litryn_source_declared declared;
            r = call_runs_lua(p->s, name, names[i].length, &declared);
            why = declared.lua         ? LITRYN_LIVE_PASTE_LUA
                  : !declared.declared ? LITRYN_LIVE_PASTE_COMMAND
                                       : why;
        }
        if (r == LITRYN_OK && why != LITRYN_LIVE_PASTE_NONE)
        {
            r = decline(p, why, names[i].start, names[i].length);
        }
    }
    return r;
}

/* A destination can lack a style or color the copied text uses. Only a
 * diagnosed name in an appearance option may be left out. A different
 * problem leaves the refusal alone. */
static litryn_result try_appearance(proposal *p, const litryn_trial_problem *problems, size_t count,
                                    size_t length)
{
    unsigned char *marks = NULL;
    litryn_result r = litryn_allocate(p->s->allocator, length, 1, (void **)&marks);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(marks, 0, length);
    bool fits = true;
    for (size_t i = 0; i < count; ++i)
    {
        const unsigned hint = problems[i].code - LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
        if (!problems[i].length || problems[i].start >= length ||
            (hint != LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN &&
             hint != LITRYN_PUBLISHING_HINT_VALUE_KIND))
        {
            fits = false;
            break;
        }
        marks[problems[i].start] = hint == LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN
                                       ? LITRYN_FRAGMENT_MISSING_STYLE
                                       : LITRYN_FRAGMENT_MISSING_COLOR;
    }
    r = fits ? litryn_fragment_omit_appearance(fragment_of(p), marks, &p->next) : r;
    litryn_deallocate(p->s->allocator, marks, length, 1);
    return r;
}

/* Whether the document takes the fragment as it is, where it goes, in the place of [from, to): it
 * has no problem there. */
static litryn_result check_meaning(proposal *p, size_t from, size_t to)
{
    litryn_live_session *s = p->s;
    size_t length = 0;
    size_t count = 0;
    const unsigned char *bytes = litryn_fragment_bytes(fragment_of(p), &length);
    const litryn_fragment_part *parts = litryn_fragment_parts(fragment_of(p), &count);
    const litryn_trial_place place = {.from = from,
                                      .to = to,
                                      .text = count == 1 && parts->text && !parts->header,
                                      .before = "",
                                      /* A break is the paragraph's after it. */
                                      .after = count && parts[count - 1].breaks ? "\n\n\\blankline"
                                                                                : ""};
    litryn_vector problems = {0};
    litryn_result r = litryn_vector_init(&problems, s->allocator, sizeof(litryn_trial_problem),
                                         _Alignof(litryn_trial_problem));
    r = r == LITRYN_OK ? litryn_source_trial_text(s, &place, bytes, length, &problems) : r;
    if (r == LITRYN_OK && problems.length)
    {
        const litryn_trial_problem *first = problems.data;
        r = decline(p, LITRYN_LIVE_PASTE_PROBLEM, sent_offset(p, first->start), first->length);
        p->report->problem = first->code;
        r = p->copied && length ? try_appearance(p, first, problems.length, length) : r;
    }
    litryn_vector_destroy(&problems);
    return r;
}

/* The bytes the paste replaces and the kind of place they are; *own false where only the plain
 * text's own planners write, another file's or generated text. */
static litryn_result place_of(proposal *p, const native_selection *proved, bool *own)
{
    const litryn_forward_targets *targets = &proved->owner->edits;
    p->from = proved->source.start;
    p->to = p->from + proved->source.length;
    *own = false;
    if (proved->first_target >= litryn_forward_target_count(targets))
    {
        return LITRYN_OK;
    }
    const litryn_forward_target target =
        litryn_forward_target_at(targets, NULL, proved->first_target);
    if (proved->first_target != proved->last_target || target.kind == LITRYN_FORWARD_TARGET_TEXT ||
        target.kind == LITRYN_FORWARD_TARGET_OBJECT)
    {
        litryn_result r = litryn_live_edit_range(p->s, proved, &p->from, &p->to, own);
        size_t call = 0;
        r = r == LITRYN_OK && *own ? litryn_live_inline_call(p->s, proved->source.start, &call) : r;
        p->place = call ? LITRYN_GENERAL_PASTE_ONE_PARAGRAPH : LITRYN_GENERAL_PASTE_TEXT;
        return r;
    }
    litryn_authored_origin whole;
    if (litryn_edit_node_whole(document_authored(p->s), target.owner, &whole) != LITRYN_OK ||
        whole.source_entry)
    {
        return LITRYN_OK;
    }
    *own = true;
    if (target.kind == LITRYN_FORWARD_TARGET_BLANKLINE)
    {
        p->from = whole.start;
        p->to = whole.start + whole.length;
    }
    p->place = target.kind == LITRYN_FORWARD_TARGET_GAP ? LITRYN_GENERAL_PASTE_BETWEEN
                                                        : LITRYN_GENERAL_PASTE_TEXT;
    return LITRYN_OK;
}

/* A reference to an element of the fragment whose id the plan leaves out, its text joining the
 * paragraph there, reaches nothing: it declines the paste. */
static litryn_result check_shed(proposal *p, const litryn_general_edit *plan)
{
    size_t count = 0;
    size_t length = 0;
    const litryn_fragment *f = fragment_of(p);
    const litryn_fragment_name *names = litryn_fragment_names(f, &count);
    const unsigned char *bytes = litryn_fragment_bytes(f, &length);
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; names[i].kind == LITRYN_FRAGMENT_ID &&
                           litryn_general_edit_sheds(plan, names[i].start) && k < count;
             ++k)
        {
            if (names[k].kind == LITRYN_FRAGMENT_TARGET && names[k].length == names[i].length &&
                !memcmp(bytes + names[k].start, bytes + names[i].start, names[i].length))
            {
                return decline(p, LITRYN_LIVE_PASTE_TARGET, sent_offset(p, names[k].start),
                               names[k].length);
            }
        }
    }
    return LITRYN_OK;
}

/* The plan of the proposal in the source with its literal groups opened, whose bytes [at[0], at[1])
 * it takes the place of: *plan NULL where none can be made, else `at` is where what it says is
 * asked. */
static litryn_result plan_at(proposal *p, size_t at[2], bool *lines, litryn_general_edit **plan)
{
    const litryn_live_session *const s = p->s;
    const litryn_u64 revision = litryn_source_revision(s->source);
    if (p->where == LITRYN_LIVE_INSERT_LINE || p->where == LITRYN_LIVE_INSERT_BEHIND)
    {
        return litryn_general_edit_paste_plan(s->allocator, s->source, revision, s->syntax, at[0],
                                              at[1], fragment_of(p), p->place,
                                              s->policy.line_ending, lines, plan);
    }
    const litryn_general_block_place where =
        p->where == LITRYN_LIVE_INSERT_FIRST   ? LITRYN_GENERAL_BLOCK_FIRST
        : p->where == LITRYN_LIVE_INSERT_BREAK ? LITRYN_GENERAL_BLOCK_BREAK
                                               : LITRYN_GENERAL_BLOCK_AFTER;
    const litryn_result r = litryn_general_edit_block_plan(
        s->allocator, s->source, revision, s->syntax, at[0], at[1], fragment_of(p), where, p->outer,
        s->policy.line_ending, plan, &at[0]);
    at[1] = at[0];
    p->left = *plan != NULL;
    return r;
}

/* The paste planned on the source with the literal groups of prose opened that its ends stand in,
 * and its place checked: *fits where the document takes it, by `edits` of the source as it stands
 * that leave the caret *post. */
static litryn_result plan_proposal(proposal *p, litryn_vector *edits, litryn_vector *bytes,
                                   litryn_authored_edit_post_selection *post, bool *fits)
{
    litryn_live_session *s = p->s;
    litryn_live_opened opened;
    litryn_general_edit *plan = NULL;
    *fits = false;
    bool lines = false;
    litryn_result r = litryn_live_opened_start(s, (const size_t[]){p->from, p->to}, 2, &opened);
    size_t at[2] = {litryn_live_opened_place(&opened, p->from),
                    litryn_live_opened_place(&opened, p->to)};
    r = r == LITRYN_OK ? plan_at(p, at, &lines, &plan) : r;
    r = r == LITRYN_OK && plan ? check_shed(p, plan) : r;
    r = r == LITRYN_OK && plan && !p->report->reason ? check_meaning(p, at[0], at[1]) : r;
    size_t count = 0;
    const litryn_fragment_part *parts = litryn_fragment_parts(fragment_of(p), &count);
    /* Code pasted in code is its characters: the plain text says as much. */
    bool literal = false;
    r = r == LITRYN_OK && !plan && count == 1 && parts->code
            ? litryn_general_edit_in_literal(s->allocator, s->source,
                                             litryn_source_revision(s->source), s->syntax, at[0],
                                             at[1], &literal)
            : r;
    if (r == LITRYN_OK && plan && !p->report->reason)
    {
        r = litryn_live_opened_plan(s, &opened, plan, post, edits, bytes);
        *fits = r == LITRYN_OK;
    }
    litryn_general_edit_destroy(plan);
    litryn_live_opened_end(&opened);
    r = r == LITRYN_OK && *fits
            ? litryn_live_planned_admits(s, NULL, edits->data, edits->length, fits)
            : r;
    if (r == LITRYN_OK && !*fits && !p->report->reason && !literal)
    {
        r = decline(p, LITRYN_LIVE_PASTE_PLACE, 0, 0);
        if (p->copied && lines && !p->lines)
        {
            p->lines = true;
            r = litryn_fragment_lines(fragment_of(p), p->text, p->text_length, &p->next);
        }
    }
    *fits = *fits && r == LITRYN_OK;
    return r;
}

/* The endnotes of what is put in are set by an `\\endnotes` after them in their text: where none
 * stands there, one goes at that text's end, in the same edits. */
static litryn_result notes_set(const proposal *p, litryn_vector *edits, litryn_vector *bytes)
{
    litryn_live_session *const s = p->s;
    const size_t count = edits->length;
    if (!count || !litryn_fragment_calls(p->sent, "endnote"))
    {
        return LITRYN_OK;
    }
    const litryn_source_edit *const made = edits->data;
    const size_t after =
        litryn_source_length(s->source) - made[count - 1].start - made[count - 1].delete_length;
    litryn_revision now = litryn_live_revision_now(s);
    now.authored = NULL; /* The places of a source that is only on its way are asked, no more. */
    now.sidecar = NULL;
    litryn_planned_revision *planned = NULL;
    litryn_general_edit *g = NULL;
    const litryn_source_edit *notes = NULL;
    size_t added = 0;
    litryn_vector all = {0};
    litryn_vector written = {0};
    litryn_result r = litryn_planned_revision_enter(s->allocator, &now, made, count, &planned);
    if (r == LITRYN_OK)
    {
        r = litryn_general_edit_endnotes_plan(
            s->allocator, s->source, litryn_source_revision(s->source), s->syntax, made->start,
            litryn_source_length(s->source) - after, s->policy.line_ending, &g);
        r = r == LITRYN_OK && g ? litryn_general_edit_batch(g, s->source, &notes, &added) : r;
        litryn_planned_revision_leave(planned, &now);
        litryn_planned_revision_destroy(planned);
    }
    if (r == LITRYN_OK && g)
    {
        r = litryn_vector_init(&all, s->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
        r = r == LITRYN_OK ? litryn_vector_init(&written, s->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? litryn_edits_compose(made, count, notes, added, &all, &written) : r;
        if (r == LITRYN_OK)
        {
            const litryn_vector was[] = {*edits, *bytes};
            *edits = all;
            *bytes = written;
            all = was[0];
            written = was[1];
        }
        litryn_vector_destroy(&written);
        litryn_vector_destroy(&all);
    }
    litryn_general_edit_destroy(g);
    return r;
}

/* The paste made, by the edits planned for it. */
static litryn_result make_proposal(proposal *p, litryn_live_edit_target id,
                                   const native_selection *caret, const litryn_vector *edits,
                                   litryn_authored_edit_post_selection *post,
                                   litryn_live_update *out)
{
    litryn_live_session *s = p->s;
    s->chosen.length = 0;
    s->taking = false;
    s->keep = 0; /* It brings its own formatting. */
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    s->limited = false;
    const litryn_result r = litryn_live_typed_apply(s, id, caret, p->text, p->text_length,
                                                    edits->data, edits->length, true, post, out);
    if (r == LITRYN_OK)
    {
        ++s->state.edit_operations;
        p->report->used = true;
    }
    if (r == LITRYN_OK && out->committed)
    {
        s->post = *post;
        s->post.beside = true; /* Its end may stand before a space a line begins with, unseen. */
    }
    return r;
}

/* The paste as one edit of the source: planned, its place checked, and made. */
static litryn_result write_proposal(proposal *p, litryn_live_edit_target id,
                                    const native_selection *caret, litryn_live_update *out)
{
    litryn_vector edits = {0};
    litryn_vector bytes = {0};
    litryn_authored_edit_post_selection post;
    bool fits = false;
    litryn_result r = litryn_vector_init(&edits, p->s->allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, p->s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? plan_proposal(p, &edits, &bytes, &post, &fits) : r;
    if (r == LITRYN_OK && fits && !edits.length)
    {
        /* It is what stands there. */
        *out = (litryn_live_update){.revision = id.revision};
        p->report->used = true;
    }
    else if (r == LITRYN_OK && fits)
    {
        r = notes_set(p, &edits, &bytes);
        r = r == LITRYN_OK ? make_proposal(p, id, caret, &edits, &post, out) : r;
    }
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    return r;
}

/* Where the bytes a selection in Source has stand, for the plan of what goes in their place. */
static litryn_result source_place(proposal *p, litryn_authored_edit_selection selected, bool *own)
{
    size_t call = 0;
    *own = selected.start <= p->s->state.source_length &&
           selected.length <= p->s->state.source_length - selected.start;
    p->from = selected.start;
    p->to = selected.start + selected.length;
    const litryn_result r = *own ? litryn_live_inline_call(p->s, selected.start, &call) : LITRYN_OK;
    p->place = call ? LITRYN_GENERAL_PASTE_ONE_PARAGRAPH : LITRYN_GENERAL_PASTE_TEXT;
    return r;
}

/* The selection moved to its end: past what was selected, which stays. */
static litryn_result selection_end(litryn_live_session *s, litryn_live_format_selection *selected)
{
    selected->source.start += selected->source.length;
    selected->source.length = 0;
    return selected->visual
               ? litryn_live_selection_edge(s, selected->target, true, &selected->target)
               : LITRYN_OK;
}

/* The selection *post, at the end of the fragment's text put in the line, moved to the text one
 * writes in it next, if it holds any. A space that ends the fragment keeps the caret behind it. */
static void in_first_text(const proposal *p, litryn_authored_edit_post_selection *post)
{
    size_t text[2];
    size_t length = 0;
    size_t count = 0;
    bool lead = false;
    bool tail = false;
    const unsigned char *const bytes = litryn_fragment_bytes(p->sent, &length);
    const litryn_fragment_part *const parts = litryn_fragment_parts(p->sent, &count);
    litryn_fragment_spaces(p->sent, &lead, &tail);
    if (tail || !litryn_fragment_first_text(p->sent, text))
    {
        return;
    }
    const size_t caret = parts[count - 1].caret ? parts[count - 1].caret : length;
    const size_t ending = p->s->policy.line_ending == LITRYN_AUTHORED_EDIT_LINE_CRLF;
    for (size_t i = text[0]; i < caret; ++i)
    {
        post->start -= 1 + (bytes[i] == '\n' ? ending : 0);
    }
    post->length = text[1] - text[0];
    post->start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->end_affinity =
        post->length ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->kind = post->end_kind =
        post->length ? LITRYN_AUTHORED_EDIT_POST_TEXT : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
}

litryn_result litryn_live_put_plan(litryn_live_session *s, litryn_live_format_selection selected,
                                   litryn_live_insert_place where, bool here, const void *source,
                                   size_t length, litryn_vector *edits, litryn_vector *bytes,
                                   litryn_authored_edit_post_selection *post,
                                   litryn_live_put_outcome *outcome)
{
    const bool block = where != LITRYN_LIVE_INSERT_LINE && where != LITRYN_LIVE_INSERT_BEHIND;
    litryn_live_paste report = {0};
    proposal p = {.s = s, .where = where, .left = block, .report = &report};
    native_selection proved;
    bool own = false;
    bool fits = false;
    *outcome = (litryn_live_put_outcome){0};
    litryn_result r = where == LITRYN_LIVE_INSERT_BEHIND ? selection_end(s, &selected) : LITRYN_OK;
    r = r != LITRYN_OK    ? r
        : selected.visual ? litryn_live_selection_get(s, selected.target, &proved)
                          : association(s, selected.target.epoch, selected.target.revision);
    r = r == LITRYN_OK && !selected.visual ? litryn_live_frontend_prepare(s) : r;
    r = r == LITRYN_OK ? litryn_fragment_read(s->allocator, source, length, &p.sent) : r;
    outcome->read = p.sent != NULL;
    if (r == LITRYN_OK && p.sent)
    {
        r = selected.visual ? place_of(&p, &proved, &own) : source_place(&p, selected.source, &own);
    }
    if (r == LITRYN_OK && own && block)
    {
        /* The words given to a command are a part of its line: a block goes behind that. */
        size_t at = p.to;
        r = litryn_live_line_past(s, &at);
        p.from = at == p.to ? p.from : at;
        p.to = at;
    }
    do
    {
        litryn_vector_clear(edits);
        litryn_vector_clear(bytes);
        report = (litryn_live_paste){0};
        r = r == LITRYN_OK && own ? plan_proposal(&p, edits, bytes, post, &fits) : r;
        outcome->problem = outcome->problem ? outcome->problem : report.problem;
        ++p.outer;
    } while (r == LITRYN_OK && own && !fits && p.left && !here);
    if (r == LITRYN_OK && fits && !block)
    {
        in_first_text(&p, post);
        r = litryn_general_edit_hyphens(s->source, s->state.revision, s->syntax, edits,
                                        &post->start);
    }
    r = r == LITRYN_OK && fits ? notes_set(&p, edits, bytes) : r;
    outcome->fits = r == LITRYN_OK && fits;
    outcome->problem = outcome->fits ? 0 : outcome->problem;
    litryn_fragment_destroy(p.sent);
    return r;
}

/* Tries the source: report->used when it is in the document, else the reason it is not, none for
 * source its plain text says as much as. */
static litryn_result paste_source(proposal *p, litryn_live_edit_target id, const void *source,
                                  size_t length, litryn_live_update *out)
{
    native_selection proved;
    litryn_result r = litryn_live_ends_in_text(p->s, true, &id);
    r = r == LITRYN_OK ? litryn_live_selection_get(p->s, id, &proved) : r;
    r = r == LITRYN_OK ? litryn_fragment_read(p->s->allocator, source, length, &p->sent) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!p->sent)
    {
        return decline(p, LITRYN_LIVE_PASTE_DAMAGED, 0, 0);
    }
    if (litryn_fragment_plain(p->sent))
    {
        return LITRYN_OK;
    }
    /* Lines are tried once. A failed style can hide failures inside it, so
     * each pass drops all diagnosed options and must shorten the fragment.
     * With no fit, report the refusal at the original clipboard bytes. */
    litryn_live_paste declined = {0};
    for (;;)
    {
        bool own = false;
        r = check_names(p);
        r = r == LITRYN_OK && !p->report->reason ? place_of(p, &proved, &own) : r;
        if (r == LITRYN_OK && !p->report->reason && !own)
        {
            r = decline(p, LITRYN_LIVE_PASTE_PLACE, 0, 0);
        }
        r = r == LITRYN_OK && !p->report->reason ? check_ids(p) : r;
        r = r == LITRYN_OK && !p->report->reason ? write_proposal(p, id, &proved, out) : r;
        if (r != LITRYN_OK || !p->next || litryn_fragment_plain(p->next))
        {
            break;
        }
        if (!declined.reason)
        {
            declined = *p->report;
        }
        *p->report = (litryn_live_paste){0};
        litryn_fragment_destroy(p->sent);
        litryn_fragment_destroy(p->kept);
        p->kept = NULL;
        p->sent = p->next;
        p->next = NULL;
        p->dropped.length = 0;
    }
    if (declined.reason && !p->report->used)
    {
        *p->report = declined;
    }
    return r;
}

litryn_result litryn_live_paste_source(litryn_live_session *s, litryn_live_edit_target id,
                                       const void *text, size_t length, const void *source,
                                       size_t source_length, litryn_live_paste *report,
                                       litryn_live_update *out)
{
    if (!s || !out || !report || (!text && length) || (!source && source_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *report = (litryn_live_paste){0};
    proposal p = {.s = s, .copied = true, .text = text, .text_length = length, .report = report};
    litryn_result r = litryn_vector_init(&p.dropped, s->allocator, sizeof(litryn_fragment_name),
                                         _Alignof(litryn_fragment_name));
    r = r == LITRYN_OK && source_length ? paste_source(&p, id, source, source_length, out) : r;
    litryn_fragment_destroy(p.next);
    litryn_fragment_destroy(p.sent);
    litryn_fragment_destroy(p.kept);
    litryn_vector_destroy(&p.dropped);
    if (r != LITRYN_OK || report->used || !length)
    {
        litryn_live_typing_formats(s, 0, NULL, 0, false);
    }
    if (r != LITRYN_OK || report->used)
    {
        return r;
    }
    if (!length)
    {
        /* Nothing to write in its place: the selection stays. */
        *out = (litryn_live_update){.revision = id.revision};
        return LITRYN_OK;
    }
    return litryn_live_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, text, length, out);
}

litryn_result litryn_live_copy_source(litryn_live_session *s, litryn_live_edit_target id,
                                      litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proved;
    size_t from = 0;
    size_t to = 0;
    bool own = false;
    litryn_result r = litryn_live_selection_get(s, id, &proved);
    if (r == LITRYN_OK)
    {
        from = proved.source.start;
        to = from + proved.source.length;
        r = litryn_live_edit_range(s, &proved, &from, &to, &own);
    }
    r = r == LITRYN_OK && own && proved.source.length && from < to
            ? litryn_general_edit_copy(s->allocator, s->source, s->state.revision, s->syntax, from,
                                       to, out)
            : r;
    if (r == LITRYN_OK)
    {
        litryn_live_copied_keep(s, &proved, true, out->data, out->length);
    }
    return r;
}
