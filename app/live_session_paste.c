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
#include "publishing.h"
#include "semantic_index.h"
#include "source_trial.h"

#include <stdio.h>
#include <string.h>

/* A paste as it is read: the fragment sent, and that without the ids the document has. */
typedef struct proposal
{
    litryn_live_session *s;
    litryn_fragment *sent, *kept;
    litryn_vector dropped; /* litryn_fragment_name: the ids left out, in order. */
    size_t from, to;       /* The bytes it replaces. */
    bool story;            /* It is an empty text's first. */
    litryn_general_paste_place place;
    litryn_live_paste *report;
} proposal;

/* Leaves the paste to its plain text: `why`, and what of the source sent is the reason. */
static litryn_result decline(proposal *p, litryn_live_paste_reason why, size_t start, size_t length)
{
    p->report->reason = why;
    p->report->start = start;
    p->report->length = length;
    return LITRYN_OK;
}

static const litryn_fragment *fragment_of(const proposal *p)
{
    return p->kept ? p->kept : p->sent;
}

/* An offset in the kept fragment as one of the source sent. */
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

/* The first problem found in [from, to) of a trial's bytes: its code and place. */
typedef struct trial_problem
{
    size_t from, to;
    unsigned code;
    size_t start, length;
} trial_problem;

static void meet(trial_problem *found, size_t code, const litryn_authored_origin *at)
{
    if (!found->code && !at->source_entry && at->start >= found->from && at->start < found->to)
    {
        found->code = (unsigned)code;
        found->start = at->start;
        found->length = at->length < found->to - at->start ? at->length : found->to - at->start;
    }
}

static void meet_issues(trial_problem *found, const litryn_semantic_issue *issues, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        meet(found, litryn_semantic_issue_code(&issues[i]), &issues[i].origin);
    }
}

/* What the graph of a trial and the text of its story `id` find wrong with the bytes `found`
 * names. No Lua runs in the text: nothing in it calls any. */
static litryn_result trial_reads(litryn_live_session *s, const litryn_source_trial *t,
                                 const char *id, trial_problem *found)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(t->graph.result, &view);
    for (size_t i = 0; r == LITRYN_OK && i < view.problem_count; ++i)
    {
        meet(found, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)view.problems[i].hint,
             &view.problems[i].origin);
    }
    const litryn_authored_result *authored = litryn_source_trial_authored(t);
    for (litryn_authored_handle node = litryn_authored_handle_null();
         r == LITRYN_OK && litryn_authored_result_next_node(authored, &node);)
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, node, &info);
        for (size_t k = 0; r == LITRYN_OK && k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            r = litryn_authored_result_issue(authored, node, k, &issue);
            if (r == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                issue.has_origin)
            {
                meet(found,
                     LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                         (size_t)litryn_publishing_lowering_hint(issue.code),
                     &issue.origin);
            }
        }
    }
    const litryn_semantic_index *index =
        r == LITRYN_OK ? litryn_publishing_semantics(t->graph.result) : NULL;
    const size_t issue_count = index ? litryn_semantic_issue_count(index) : 0;
    for (size_t i = 0; i < issue_count; ++i)
    {
        /* What the rest of the document decides is no finding of a trial without its text: a
         * target there (check_ids read them) and the page a number is read on. */
        const litryn_semantic_issue issue = litryn_semantic_issue_at(index, i);
        if (issue.kind != LITRYN_SEMANTIC_MISSING_TARGET &&
            issue.kind != LITRYN_SEMANTIC_UNLABELLED_PAGE)
        {
            meet_issues(found, &issue, 1);
        }
    }
    size_t story = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < view.story_count; ++i)
    {
        story = strcmp(view.stories[i].id, id) ? story : i;
    }
    if (r != LITRYN_OK || found->code || story == SIZE_MAX)
    {
        return r;
    }
    const litryn_semantic_pages assumed = {0}; /* No page is set: each number read is assumed. */
    litryn_document_request request = s->policy.document;
    request.untrusted = true;
    request.document = (litryn_content_document_context){.source = t->source,
                                                         .authored = authored,
                                                         .source_id = {LITRYN_SOURCE_TRIAL_ID},
                                                         .publishing = t->graph.result,
                                                         .story = story,
                                                         .pages = &assumed};
    request.revision = litryn_source_revision(t->source);
    request.source_length = litryn_source_length(t->source);
    request.identity = 1;
    litryn_document_report report = {0};
    r = litryn_document_evaluate(s->allocator, &request, &report);
    if (r == LITRYN_OK && report.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        const size_t count = litryn_document_unknown_count(report.result);
        meet_issues(found, count ? litryn_document_unknown(report.result, 0) : NULL, count);
    }
    else if (r == LITRYN_OK && !found->code)
    {
        found->code = report.hint != LITRYN_PUBLISHING_HINT_NONE
                          ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)report.hint
                          : LITRYN_PUBLISHING_HINT_PROBLEM_BASE;
        found->start = found->from;
        found->length = 0;
    }
    litryn_document_destroy(report.result);
    litryn_document_report_release(&report);
    return r;
}

/* Whether `source` spells `word` anywhere. */
static litryn_result spells(litryn_allocator allocator, const litryn_source *source,
                            const char *word, bool *found)
{
    const size_t n = strlen(word);
    const size_t length = litryn_source_length(source);
    litryn_vector bytes = {0};
    *found = false;
    litryn_result r = litryn_vector_init(&bytes, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&bytes, length + 1) : r;
    r = r == LITRYN_OK
            ? litryn_source_copy(source, litryn_source_revision(source), 0, length, bytes.data)
            : r;
    for (size_t at = 0; r == LITRYN_OK && !*found && at + n <= length; ++at)
    {
        *found = !memcmp((const char *)bytes.data + at, word, n);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Whether the document takes the fragment as it is: its declarations with one text, the fragment
 * inside the headers of the place it goes to, have no problem in it. */
static litryn_result check_meaning(proposal *p)
{
    litryn_live_session *s = p->s;
    const litryn_fragment *f = fragment_of(p);
    size_t length = 0;
    size_t closers = 0;
    const unsigned char *bytes = litryn_fragment_bytes(f, &length);
    litryn_vector text = {0};
    litryn_result r = litryn_vector_init(&text, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_source_declarations(s->source, s->syntax, &text) : r;
    /* A story's name none of the declarations spells. */
    char id[32] = "pasted";
    for (size_t n = 1, at = 0; r == LITRYN_OK && at + strlen(id) <= text.length; ++at)
    {
        if (!memcmp((const char *)text.data + at, id, strlen(id)))
        {
            snprintf(id, sizeof(id), "pasted-%zu", n++);
            at = 0;
        }
    }
    r = r == LITRYN_OK ? litryn_vector_append(&text, "\\paginate(", 10) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&text, id, strlen(id)) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&text, "){", 2) : r;
    r = r == LITRYN_OK
            ? litryn_general_edit_paste_headers(s->allocator, s->source, s->state.revision,
                                                s->syntax, p->from, p->to, f, &text, &closers)
            : r;
    trial_problem found = {.from = text.length, .to = text.length + length};
    r = r == LITRYN_OK ? litryn_vector_append(&text, bytes, length) : r;
    for (size_t i = 0; r == LITRYN_OK && i < closers; ++i)
    {
        r = litryn_vector_append(&text, "}", 1);
    }
    /* An endnote is collected where the document collects them. */
    bool collects = false;
    r = r == LITRYN_OK ? spells(s->allocator, s->source, "\\endnotes", &collects) : r;
    r = r == LITRYN_OK && collects ? litryn_vector_append(&text, "\n\n\\endnotes", 11) : r;
    r = r == LITRYN_OK ? litryn_vector_append(&text, "}", 1) : r;
    litryn_source_trial trial = {0};
    r = r == LITRYN_OK ? litryn_source_trial_create(s, s->allocator, text.data, text.length, &trial)
                       : r;
    if (r == LITRYN_OK && trial.ready)
    {
        r = trial_reads(s, &trial, id, &found);
    }
    else if (r == LITRYN_OK)
    {
        found.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)trial.hint;
        found.start = found.from;
        found.length = 0;
    }
    if (r == LITRYN_OK && found.code)
    {
        const size_t start = found.start - found.from;
        r = decline(p, LITRYN_LIVE_PASTE_PROBLEM, sent_offset(p, start), found.length);
        p->report->problem = found.code;
    }
    litryn_source_trial_destroy(&trial);
    litryn_vector_destroy(&text);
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
        bool single = false;
        r = r == LITRYN_OK && *own ? litryn_live_inline_body(p->s, proved->source.start, &single)
                                   : r;
        p->place = single ? LITRYN_GENERAL_PASTE_ONE_PARAGRAPH : LITRYN_GENERAL_PASTE_TEXT;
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
    p->story = target.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY;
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

/* The paste as one edit of the source: planned, its place checked, and made. */
static litryn_result write_proposal(proposal *p, litryn_live_edit_target id,
                                    litryn_live_update *out)
{
    litryn_live_session *s = p->s;
    litryn_general_edit *plan = NULL;
    bool clean = false;
    litryn_result r = litryn_general_edit_paste_plan(s->allocator, s->source, s->state.revision,
                                                     s->syntax, p->from, p->to, fragment_of(p),
                                                     p->place, s->policy.line_ending, &plan);
    r = r == LITRYN_OK && plan ? check_shed(p, plan) : r;
    r = r == LITRYN_OK && plan && !p->report->reason ? litryn_general_edit_verify(plan, &clean) : r;
    r = r == LITRYN_OK && plan && !p->report->reason ? check_meaning(p) : r;
    size_t count = 0;
    const litryn_fragment_part *parts = litryn_fragment_parts(fragment_of(p), &count);
    /* Code pasted in code is its characters: the plain text says as much. */
    bool literal = false;
    r = r == LITRYN_OK && !plan && count == 1 && parts->code
            ? litryn_general_edit_in_literal(s->allocator, s->source, s->state.revision, s->syntax,
                                             p->from, p->to, &literal)
            : r;
    if (r == LITRYN_OK && !clean && !p->report->reason && !literal)
    {
        r = decline(p, LITRYN_LIVE_PASTE_PLACE, 0, 0);
    }
    if (r == LITRYN_OK && clean && !p->report->reason)
    {
        s->run = (litryn_live_key_run){0};
        s->selected_length = 0;
        s->repeats = 0;
        s->taking = s->keep_style = s->typing_opens = false;
        s->toggled = 0;
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
        s->limited = false;
        const size_t edits = litryn_general_edit_count(plan);
        litryn_source_edit first =
            edits ? *litryn_general_edit_edits(plan) : (litryn_source_edit){0};
        litryn_authored_edit_post_selection post = litryn_general_edit_post(plan);
        unsigned char *held = NULL;
        size_t size = 0;
        size_t lead = 0;
        const bool story = p->story && first.start == p->from;
        r = edits == 1 ? litryn_live_first_text(s, story, &first, &post, &held, &size, &lead) : r;
        r = r == LITRYN_OK
                ? litryn_live_apply(s, id.epoch, id.revision,
                                    held ? &first : litryn_general_edit_edits(plan), edits, out)
                : r;
        if (held)
        {
            litryn_deallocate(s->allocator, held, size, 1);
        }
        if (r == LITRYN_OK)
        {
            ++s->state.edit_operations;
            p->report->used = true;
        }
        if (r == LITRYN_OK && out->committed)
        {
            s->post = post;
        }
    }
    litryn_general_edit_destroy(plan);
    return r;
}

/* Tries the source: report->used when it is in the document, else the reason it is not, none for
 * source its plain text says as much as. */
static litryn_result paste_source(proposal *p, litryn_live_edit_target id, const void *source,
                                  size_t length, litryn_live_update *out)
{
    native_selection proved;
    if (length > LITRYN_FRAGMENT_BYTES)
    {
        return decline(p, LITRYN_LIVE_PASTE_LIMIT, 0, 0);
    }
    litryn_result r = litryn_live_selection_get(p->s, id, &proved);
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
    bool own = false;
    r = check_names(p);
    r = r == LITRYN_OK && !p->report->reason ? place_of(p, &proved, &own) : r;
    if (r == LITRYN_OK && !p->report->reason && !own)
    {
        r = decline(p, LITRYN_LIVE_PASTE_PLACE, 0, 0);
    }
    r = r == LITRYN_OK && !p->report->reason ? check_ids(p) : r;
    return r == LITRYN_OK && !p->report->reason ? write_proposal(p, id, out) : r;
}

litryn_result litryn_live_paste_source(litryn_live_session *s, litryn_live_edit_target id,
                                       const void *text, size_t length, const void *source,
                                       size_t source_length, litryn_live_paste *report,
                                       litryn_live_update *out,
                                       litryn_authored_edit_measurement *work)
{
    if (!s || !out || !work || !report || (!text && length) || (!source && source_length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *report = (litryn_live_paste){0};
    *work = (litryn_authored_edit_measurement){0};
    proposal p = {.s = s, .report = report};
    litryn_result r = litryn_vector_init(&p.dropped, s->allocator, sizeof(litryn_fragment_name),
                                         _Alignof(litryn_fragment_name));
    r = r == LITRYN_OK && source_length ? paste_source(&p, id, source, source_length, out) : r;
    litryn_fragment_destroy(p.sent);
    litryn_fragment_destroy(p.kept);
    litryn_vector_destroy(&p.dropped);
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
    return litryn_live_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, text, length, out, work);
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
    return r == LITRYN_OK && own && from < to
               ? litryn_general_edit_copy(s->allocator, s->source, s->state.revision, s->syntax,
                                          from, to, out)
               : r;
}
