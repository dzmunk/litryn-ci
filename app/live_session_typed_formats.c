/* Text typed at a caret with formats chosen there. Its edits are planned as for any text; what was
 * chosen is then changed of it before anything is written, in a private text: the paragraphs the
 * source has round the caret, the typed words among them. Only those are read, so that typing costs
 * the same in a long document. */
#include "live_session_typed_formats.h"
#include "edit_general.h"
#include "live_session_breaks.h"
#include "source_edits.h"
#include "text_seam.h"

#include <string.h>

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

/* The source id a private text is read as. */
#define TYPED_SOURCE_ID UINT64_C(11106)

/* The private text -------------------------------------------------------------------------- */

static const unsigned char text_opens[] = "\\paginate(a){";
static const unsigned char text_closes[] = "}";
#define TEXT_START (sizeof(text_opens) - 1)

/* A run of it: bytes `written` there, or the source's from `start`; `hidden`, paragraphs of the
 * source that it leaves out at this place. */
typedef struct text_run
{
    const unsigned char *written;
    size_t start, length;
    bool hidden;
} text_run;

/* The private text with the typed text in it, as the formats changed so far leave it. */
typedef struct typed_text
{
    const struct typed_plan *plan;
    litryn_vector runs;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_handle content; /* The Content of all of it. */
    size_t problems;
} typed_text;

typedef struct typed_plan
{
    litryn_live_session *s;
    litryn_live_text_place place; /* The caret, */
    size_t context;               /* the context text typed there stands in, */
    litryn_format_text held;      /* and the source's text round it, where that is read. */
    litryn_forward_nearby near;
    typed_text text;
    size_t at[2];             /* The typed text there, */
    size_t named;             /* and the bytes from a name's end written for it, 0 for none. */
    litryn_held_text written; /* What the formats write. */
    bool alone;               /* The text holds what one edit inserts, and nothing round it. */
    bool made;                /* A format changed it. */
    bool opened;              /* A literal group of prose in it was opened for one. */
    bool ended;               /* The typed text ends inside the commands round its last word. */
    /* Why the first format that the typed text does not take is not taken. */
    litryn_authored_edit_capability refused;
} typed_plan;

static bool space_at(const unsigned char *bytes, size_t at)
{
    return bytes[at] == ' ' || bytes[at] == '\t' || bytes[at] == '\n' || bytes[at] == '\r';
}

static litryn_result run_put(litryn_vector *runs, text_run run)
{
    text_run *const last = runs->length ? (text_run *)runs->data + runs->length - 1 : NULL;
    if (last && !last->written && !run.written && !last->hidden && !run.hidden &&
        last->start + last->length == run.start)
    {
        last->length += run.length;
        return LITRYN_OK;
    }
    return run.length ? litryn_vector_append(runs, &run, 1) : LITRYN_OK;
}

static litryn_result written_put(litryn_vector *runs, const void *bytes, size_t length)
{
    return run_put(runs, (text_run){.written = bytes, .length = length});
}

static litryn_result source_put(litryn_vector *runs, size_t start, size_t end)
{
    return run_put(runs, (text_run){.start = start, .length = end - start});
}

/* The part of a run from its byte `from` up to `to`. */
static litryn_result part_put(litryn_vector *runs, text_run run, size_t from, size_t to)
{
    run.written = run.written ? run.written + from : NULL;
    run.start += from;
    run.length = to - from;
    return run_put(runs, run);
}

/* The edit among `edits` whose insert the place `at` of the source they make ends or stands in, and
 * where that insert begins there; NONE for none. */
static size_t edit_at_place(const litryn_source_edit *edits, size_t count, size_t at, size_t *start)
{
    size_t added = 0;
    size_t removed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        *start = edits[i].start + added - removed;
        if (*start < at && at <= *start + edits[i].insert_length)
        {
            return i;
        }
        added += edits[i].insert_length;
        removed += edits[i].delete_length;
    }
    return NONE;
}

/* Where a space, a tab or a line ending that ends at `at` of `bytes` begins, itself or the atom
 * that stands for it; `at` where none does. */
static size_t space_before(const unsigned char *bytes, size_t from, size_t at)
{
    static const char name_end[] = LITRYN_EDIT_NAME_END;
    static const char *const names[] = {"\\space", "\\tab", "\\newline", "\\blankline"};
    if (at > from && space_at(bytes, at - 1))
    {
        return at - 1;
    }
    const size_t ends = sizeof(name_end) - 1;
    const bool ended = at - from >= ends && !memcmp(bytes + at - ends, name_end, ends);
    const size_t name = at - (ended ? ends : 0);
    for (size_t k = 0; k < sizeof(names) / sizeof(*names); ++k)
    {
        const size_t length = strlen(names[k]);
        if (name - from >= length && !memcmp(bytes + name - length, names[k], length))
        {
            return name - length;
        }
    }
    return at;
}

/* The text is read from its last byte to its first as the plans spell it, so that what they write
 * before it is none of it: a name's end, spaces before the caret spelled anew, the headers of what
 * a deletion kept. What is pasted with its source is spelled otherwise. */
size_t litryn_live_typed_start(const unsigned char *insert, size_t from, size_t end,
                               const unsigned char *text, size_t length)
{
    size_t at = end;
    for (size_t t = length; t;)
    {
        if (!space_at(text, t - 1))
        {
            if (at == from || insert[at - 1] != text[t - 1])
            {
                return from;
            }
            --at;
            --t;
            size_t escapes = 0;
            while (at - escapes > from && insert[at - escapes - 1] == '\\')
            {
                ++escapes;
            }
            at -= text[t] < 0x80 && escapes % 2;
            continue;
        }
        /* Spaces stand each for one; line endings with the spaces beside them for any. */
        size_t first = t;
        bool line = false;
        while (first && space_at(text, first - 1))
        {
            --first;
            line = line || text[first] == '\n' || text[first] == '\r';
        }
        for (size_t left = t - first; left; left -= !line)
        {
            const size_t before = space_before(insert, from, at);
            if (before == at)
            {
                if (!line)
                {
                    return from;
                }
                break;
            }
            at = before;
        }
        t = first;
    }
    return at;
}

/* How many bytes before `at` of an insert the end of a command's name stands that is written there
 * for the text at `at`, before it or before the dot it took in; 0 for none. */
static size_t name_end_before(const unsigned char *insert, size_t at)
{
    static const char name_end[] = LITRYN_EDIT_NAME_END;
    const size_t ends = sizeof(name_end) - 1;
    const size_t back = ends + (at && insert[at - 1] == '.');
    return at >= back && !memcmp(insert + at - back, name_end, ends) ? back : 0;
}

/* The private text's runs with `edits` in it, of which edit `in` holds the typed text; *fits false
 * where they reach what is not read. */
static litryn_result runs_make(typed_plan *p, const litryn_source_edit *edits, size_t count,
                               size_t in, bool *fits)
{
    const litryn_format_gap *const gaps = p->held.gaps.data;
    litryn_vector *const runs = &p->text.runs;
    size_t at = p->held.body_start;
    size_t shown = TEXT_START; /* The private text's length so far. */
    size_t gap = 0;
    *fits = false;
    TRY(written_put(runs, text_opens, TEXT_START));
    for (size_t i = 0; i <= count; ++i)
    {
        const size_t until = i < count ? edits[i].start : p->held.body_end;
        if (until < at || until > p->held.body_end)
        {
            return LITRYN_OK;
        }
        for (; gap < p->held.gaps.length && gaps[gap].start < until; ++gap)
        {
            const litryn_format_gap out = gaps[gap];
            if (out.start < at || out.end > until)
            {
                return LITRYN_OK;
            }
            TRY(source_put(runs, at, out.start));
            TRY(run_put(
                runs,
                (text_run){.start = out.start, .length = out.end - out.start, .hidden = true}));
            shown += out.start - at;
            at = out.end;
        }
        TRY(source_put(runs, at, until));
        shown += until - at;
        at = until;
        if (i < count)
        {
            p->at[0] += i == in ? shown : 0;
            p->at[1] += i == in ? shown : 0;
            TRY(written_put(runs, edits[i].insert, edits[i].insert_length));
            shown += edits[i].insert_length;
            at += edits[i].delete_length;
        }
    }
    *fits = at == p->held.body_end;
    return written_put(runs, text_closes, sizeof(text_closes) - 1);
}

/* The text's runs with the planned `edits` of it made, in `out`; *fits false where one takes bytes
 * on both sides of paragraphs that are left out. */
static litryn_result runs_change(const typed_plan *p, const litryn_vector *edits,
                                 litryn_vector *out, bool *fits)
{
    const text_run *const runs = p->text.runs.data;
    const litryn_source_edit *const e = edits->data;
    const size_t count = edits->length;
    size_t next = 0;
    size_t at = 0;   /* The run's place, */
    size_t gone = 0; /* up to which the edits before `next` take the text. */
    *fits = true;
    for (size_t i = 0; *fits && i < p->text.runs.length; ++i)
    {
        const text_run run = runs[i];
        if (run.hidden)
        {
            /* What is written where paragraphs are left out stands on the caret's side of them. */
            if (at >= p->at[1] && next < count && e[next].start == at && !e[next].delete_length)
            {
                TRY(written_put(out, e[next].insert, e[next].insert_length));
                ++next;
            }
            *fits = gone <= at;
            TRY(run_put(out, run));
            continue;
        }
        const size_t end = at + run.length;
        size_t from = gone > at ? (gone < end ? gone : end) : at;
        for (; next < count && e[next].start < end; ++next)
        {
            TRY(part_put(out, run, from - at, e[next].start - at));
            TRY(written_put(out, e[next].insert, e[next].insert_length));
            gone = e[next].start + e[next].delete_length;
            from = gone < end ? gone : end;
        }
        TRY(part_put(out, run, from - at, run.length));
        at = end;
    }
    *fits = *fits && next == count;
    return LITRYN_OK;
}

/* The bytes of a text's runs, with the paragraphs left out in [within[0], within[1]) of the source
 * where `within` is given. */
static litryn_result runs_bytes(const typed_text *x, const size_t *within, litryn_vector *out)
{
    const text_run *const run = x->runs.data;
    const litryn_live_session *const s = x->plan->s;
    for (size_t i = 0; i < x->runs.length; ++i)
    {
        if (run[i].hidden && (!within || run[i].start < within[0] || run[i].start >= within[1]))
        {
            continue;
        }
        if (run[i].written)
        {
            TRY(litryn_vector_append(out, run[i].written, run[i].length));
            continue;
        }
        TRY(litryn_vector_reserve(out, out->length + run[i].length));
        TRY(litryn_source_copy(s->source, s->state.revision, run[i].start, run[i].length,
                               (unsigned char *)out->data + out->length));
        out->length += run[i].length;
    }
    return LITRYN_OK;
}

/* Where place `at` of a text is once the paragraphs left out in [within[0], within[1]) of the
 * source stand in it: before those left out just there, or `past` them. */
static size_t place_with(const typed_text *x, size_t at, bool past, const size_t within[2])
{
    const text_run *const run = x->runs.data;
    size_t shown = 0;
    size_t hidden = 0;
    for (size_t i = 0; i < x->runs.length; ++i)
    {
        const bool in = run[i].hidden && run[i].start >= within[0] && run[i].start < within[1];
        const size_t end = shown + (run[i].hidden ? 0 : run[i].length);
        if (!run[i].hidden && (past ? at < end : at <= end))
        {
            break;
        }
        hidden += in ? run[i].length : 0;
        shown = end;
    }
    return at + hidden;
}

/* Where the source has the bytes [start, end) of a text, all of them one run of its own; NONE where
 * it has not. */
static size_t source_place(const typed_text *x, size_t start, size_t end)
{
    const text_run *const run = x->runs.data;
    size_t at = 0;
    for (size_t i = 0; i < x->runs.length; ++i)
    {
        if (run[i].hidden)
        {
            continue;
        }
        if (start < at + run[i].length)
        {
            return run[i].written || end > at + run[i].length ? NONE : run[i].start + (start - at);
        }
        at += run[i].length;
    }
    return NONE;
}

static void text_destroy(typed_text *x)
{
    litryn_authored_result_destroy(x->authored);
    litryn_syntax_tree_destroy(x->syntax);
    litryn_token_stream_destroy(x->tokens);
    litryn_source_destroy(x->source);
    litryn_vector_destroy(&x->runs);
}

static litryn_result text_parse(typed_text *x)
{
    const litryn_allocator allocator = x->plan->s->allocator;
    litryn_vector bytes;
    TRY(litryn_vector_init(&bytes, allocator, 1, 1));
    litryn_result r = runs_bytes(x, NULL, &bytes);
    r = r == LITRYN_OK ? litryn_source_create(allocator, bytes.data, bytes.length, &x->source) : r;
    litryn_vector_destroy(&bytes);
    TRY(r);
    TRY(litryn_token_stream_create(allocator, &x->tokens));
    TRY(litryn_syntax_tree_create(allocator, &x->syntax));
    const litryn_u64 revision = litryn_source_revision(x->source);
    TRY(litryn_token_stream_lex(x->tokens, x->source, revision));
    TRY(litryn_syntax_tree_parse(x->syntax, x->source, x->tokens, revision));
    TRY(litryn_authored_lower_full(allocator, x->source, x->syntax,
                                   (litryn_source_id){TYPED_SOURCE_ID}, &x->authored));
    x->problems = litryn_syntax_tree_diagnostic_count(x->syntax);
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(x->authored, &h);)
    {
        litryn_authored_node_info info;
        TRY(litryn_authored_result_node(x->authored, h, &info));
        x->problems += info.issue_count;
    }
    litryn_authored_handle root;
    litryn_vector held;
    TRY(litryn_authored_result_root_content(x->authored, &root));
    TRY(litryn_vector_init(&held, allocator, sizeof(litryn_authored_held_body),
                           _Alignof(litryn_authored_held_body)));
    r = litryn_authored_held_bodies(x->authored, root, TEXT_START, &held);
    x->content = r == LITRYN_OK && held.length
                     ? ((const litryn_authored_held_body *)held.data)->body
                     : litryn_authored_handle_null();
    litryn_vector_destroy(&held);
    return r;
}

/* What the publication made of a call of the private text: what it made of the source's there. */
static litryn_format_piece_kind call_kind(const typed_text *x, litryn_authored_handle construct)
{
    const litryn_format_text *const held = &x->plan->held;
    const litryn_format_piece *const pieces = held->pieces.data;
    litryn_authored_origin whole;
    const litryn_result r = litryn_edit_node_whole(x->authored, construct, &whole);
    const size_t at =
        r == LITRYN_OK && whole.length ? source_place(x, whole.start, whole.start + 1) : NONE;
    size_t low = 0;
    size_t high = held->pieces.length;
    while (at != NONE && low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool before = pieces[mid].start < at;
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    return at != NONE && low < held->pieces.length && pieces[low].start == at &&
                   litryn_authored_handle_is_valid(pieces[low].node)
               ? pieces[low].kind
               : LITRYN_FORMAT_WORDS;
}

static bool call_object(const void *context, litryn_authored_handle construct)
{
    return call_kind(context, construct) == LITRYN_FORMAT_CARRIED;
}

static bool call_problem(const void *context, litryn_authored_handle construct)
{
    return call_kind(context, construct) == LITRYN_FORMAT_TROUBLE;
}

/* The words [start, end) of a private text and the commands round them. */
static litryn_result text_words(const typed_text *x, size_t start, size_t end,
                                litryn_format_text *out)
{
    const litryn_format_text_request request = {
        .allocator = x->plan->s->allocator,
        .source = x->source,
        .source_id = {TYPED_SOURCE_ID},
        .revision = litryn_source_revision(x->source),
        .syntax = x->syntax,
        .authored = x->authored,
        .content = x->content,
        .realized = {.object = call_object, .context = x, .problem = call_problem},
        .start = start,
        .end = end,
        .compact = x->plan->s->typing_compact};
    return litryn_format_text_read(&request, out);
}

/* Which command of the source's text command `k` of a private one is: NONE for one it has not, or
 * with `whole` for one whose opening it has not as it is, but for its body's delimiter, which a
 * literal group typed in changes. */
static size_t scope_held(const typed_text *x, const litryn_format_scope *scope, bool whole)
{
    const litryn_format_text *const held = &x->plan->held;
    const litryn_format_scope *const scopes = held->scopes.data;
    const size_t at = source_place(x, scope->start, whole ? scope->body : scope->start + 1);
    size_t low = 0;
    size_t high = held->scopes.length;
    while (at != NONE && low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const bool before = scopes[mid].start < at;
        low = before ? mid + 1 : low;
        high = before ? high : mid;
    }
    return at != NONE && low < held->scopes.length && scopes[low].start == at ? low : NONE;
}

/* The change ------------------------------------------------------------------------------- */

static litryn_result plan_start(typed_plan *p, litryn_live_session *s)
{
    *p = (typed_plan){.s = s, .place = {.kept = {NONE, NONE}}, .text.plan = p};
    litryn_held_text_init(&p->written, s->allocator);
    return litryn_vector_init(&p->text.runs, s->allocator, sizeof(text_run), _Alignof(text_run));
}

static void plan_destroy(typed_plan *p)
{
    litryn_format_text_destroy(&p->held);
    text_destroy(&p->text);
    litryn_held_text_destroy(&p->written);
}

/* The source's text at the caret. */
static litryn_result caret_read(typed_plan *p, const native_selection *caret)
{
    litryn_live_session *const s = p->s;
    p->place.owner = caret->owner;
    p->place.view = caret->view;
    p->place.start = p->place.end = caret->source.start;
    p->place.logical_start = p->place.logical_end = caret->logical;
    p->place.target = caret->target;
    TRY(litryn_live_caret_context(caret, &p->context));
    TRY(litryn_live_caret_content(s, caret, &p->place.content));
    p->near = (litryn_forward_nearby){
        .targets = &p->place.owner->edits, .at = p->place.target, .view = &p->place.view};
    const litryn_format_text_request request = {.allocator = s->allocator,
                                                .source = s->source,
                                                .source_id = p->place.view.identity.source_id,
                                                .revision = s->state.revision,
                                                .syntax = s->syntax,
                                                .authored = document_authored(s),
                                                .content = p->place.content,
                                                .realized = litryn_forward_realized(&p->near),
                                                .start = p->place.start,
                                                .end = p->place.end};
    return litryn_format_text_read(&request, &p->held);
}

/* Whether the typed text begins or ends inside a letter as it is displayed: a mark typed after a
 * letter is that letter's, and so are its formats. */
static litryn_result joins_letter(const native_selection *caret, const void *text, size_t length,
                                  bool *out)
{
    const litryn_text_itemization_view *const records = &caret->view.records;
    const size_t paragraph = litryn_live_selection_paragraph(caret, caret->target);
    *out = false;
    if (paragraph >= caret->view.paragraph_count)
    {
        return LITRYN_OK;
    }
    const litryn_text_paragraph of = litryn_text_paragraph_get(records, paragraph);
    litryn_text_cursor c = {0};
    const unsigned char *const shown =
        litryn_text_bytes_at(records, &c, of.logical_start, of.logical_length);
    if (!shown || caret->logical < of.logical_start ||
        caret->logical > of.logical_start + of.logical_length)
    {
        return LITRYN_OK;
    }
    const size_t before = caret->logical - of.logical_start;
    bool apart;
    size_t joined;
    TRY(litryn_text_seam(shown, before, text, length, shown + before, of.logical_length - before,
                         &apart, &joined));
    *out = !apart;
    return LITRYN_OK;
}

static litryn_format_change change_of(const litryn_live_typing_format *format)
{
    if (!format->property)
    {
        return litryn_live_mark_change(format->mark, format->on);
    }
    return (litryn_format_change){.property = format->property,
                                  .value = (const unsigned char *)format->value,
                                  .length = format->length,
                                  .mark = LITRYN_FORMAT_FORMAT,
                                  .on = true,
                                  .paragraphs = strcmp(format->property, "style") != 0};
}

/* What the edits of one format write, kept while the plan is. */
static litryn_result edits_keep(typed_plan *p, litryn_vector *edits)
{
    litryn_source_edit *const e = edits->data;
    for (size_t i = 0; i < edits->length; ++i)
    {
        char *kept;
        if (e[i].insert_length)
        {
            TRY(litryn_held_text_make(&p->written, e[i].insert_length, &kept));
            memcpy(kept, e[i].insert, e[i].insert_length);
            e[i].insert = kept;
        }
    }
    return LITRYN_OK;
}

/* A name's end written before the typed text goes where the command that is now written there needs
 * none; the typed `words` then stand that much sooner. */
static litryn_result name_end_dropped(typed_plan *p, litryn_vector *edits, size_t words[2])
{
    const size_t ends = sizeof(LITRYN_EDIT_NAME_END) - 1;
    const litryn_source_edit *const e = edits->data;
    size_t k = 0;
    while (k < edits->length && e[k].start < p->at[0])
    {
        ++k;
    }
    const unsigned char *const written = k < edits->length ? e[k].insert : NULL;
    if (!p->named || !written || e[k].start != p->at[0] || e[k].insert_length < 2 ||
        litryn_edit_name_needs_end(written[0], written[1]) ||
        (k && e[k - 1].start + e[k - 1].delete_length > p->at[0] - p->named))
    {
        return LITRYN_OK;
    }
    const litryn_source_edit drop = {.start = p->at[0] - p->named, .delete_length = ends};
    TRY(litryn_vector_append(edits, &drop, 1));
    litryn_source_edit *const all = edits->data;
    memmove(all + k + 1, all + k, (edits->length - 1 - k) * sizeof(*all));
    all[k] = drop;
    words[0] -= ends;
    words[1] -= ends;
    p->named = 0;
    return LITRYN_OK;
}

/* The text with `edits` of one format made, which leave its words at `words` and the end of what
 * was typed `last` bytes past them; *made false where it would not read as it did but for the
 * format. */
static litryn_result text_become(typed_plan *p, const litryn_vector *edits, const size_t words[2],
                                 bool ended, bool *made)
{
    const litryn_source_edit *const e = edits->data;
    typed_text next = {.plan = p};
    bool fits;
    size_t end = p->at[1];
    litryn_result r =
        litryn_vector_init(&next.runs, p->s->allocator, sizeof(text_run), _Alignof(text_run));
    r = r == LITRYN_OK ? runs_change(p, edits, &next.runs, &fits) : r;
    r = r == LITRYN_OK && fits ? text_parse(&next) : r;
    *made = r == LITRYN_OK && fits && next.problems <= p->text.problems;
    if (!*made)
    {
        text_destroy(&next);
        return r;
    }
    for (size_t i = 0; i < edits->length && e[i].start < p->at[1]; ++i)
    {
        end = end + e[i].insert_length - e[i].delete_length;
    }
    text_destroy(&p->text);
    p->text = next;
    p->at[0] = words[0];
    p->at[1] = ended ? words[1] : end;
    p->ended = ended;
    p->made = true;
    return LITRYN_OK;
}

/* Whether a change names a style the document has not. A trial's is told as the problem it is. */
static litryn_result style_missing(const typed_plan *p, const litryn_format_change *change,
                                   bool *out)
{
    *out = false;
    if (p->s->trying || !change->length || strcmp(change->property, "style") != 0)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_live_style_named(p->s, p->place.view.identity.source_id,
                                                    (const char *)change->value);
    *out = r == LITRYN_ERROR_INVALID_ARGUMENT;
    return *out ? LITRYN_OK : r;
}

/* The literal groups of prose opened that the planned `edits` of the text write into, *opens
 * whether there are any: what was planned holds no longer then. */
static litryn_result groups_opened(typed_plan *p, const litryn_format_text *t,
                                   const litryn_vector *edits, bool *opens)
{
    const litryn_allocator allocator = p->s->allocator;
    litryn_vector places;
    litryn_vector open = {0};
    TRY(litryn_vector_init(&places, allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = litryn_format_groups_written(t, edits, &places);
    *opens = r == LITRYN_OK && places.length;
    if (*opens)
    {
        r = litryn_vector_init(&open, allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
        r = r == LITRYN_OK
                ? litryn_general_edit_groups_open(p->text.source,
                                                  litryn_source_revision(p->text.source),
                                                  p->text.syntax, places.data, places.length, &open)
                : r;
    }
    if (*opens && r == LITRYN_OK)
    {
        const size_t words[2] = {litryn_edits_place(open.data, open.length, p->at[0]),
                                 litryn_edits_place(open.data, open.length, p->at[1])};
        const bool changed = p->made;
        bool made = false;
        r = text_become(p, &open, words, true, &made);
        r = r == LITRYN_OK && !made ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        p->made = changed;
        p->opened = true;
    }
    litryn_vector_destroy(&open);
    litryn_vector_destroy(&places);
    return r;
}

/* One format chosen, changed of the typed words; *why, which says why text there takes none, is
 * capable where they take it. *opens where a literal group was opened for it instead, and the text
 * is to be read again. */
static litryn_result format_change(typed_plan *p, const litryn_format_change *change,
                                   litryn_format_text *t, litryn_vector *edits,
                                   litryn_vector *bytes, litryn_authored_edit_capability *why,
                                   bool *opens)
{
    litryn_live_session *const s = p->s;
    const litryn_format_piece *const pieces = t->pieces.data;
    const size_t size = (t->scopes.length + 1) * sizeof(size_t);
    bool takes = false;
    bool missing;
    for (size_t i = t->first; !takes && i < t->last; ++i)
    {
        takes = litryn_format_piece_takes(t, &pieces[i], change);
    }
    TRY(style_missing(p, change, &missing));
    if (!takes || missing)
    {
        *why = missing ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT : *why;
        return LITRYN_OK;
    }
    size_t *from;
    TRY(litryn_allocate(s->allocator, size, _Alignof(size_t), (void **)&from));
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        from[k] = scope_held(&p->text, (const litryn_format_scope *)t->scopes.data + k, true);
    }
    litryn_result r = litryn_live_text_typed(s, &p->place, &p->held, p->context, t, from, change);
    litryn_deallocate(s->allocator, from, size, _Alignof(size_t));
    TRY(r);
    TRY(litryn_format_text_change(t, change));
    size_t words[2] = {NONE, NONE};
    const bool ended = pieces[t->last - 1].end == p->at[1];
    TRY(litryn_format_text_edits(t, edits, bytes, words, why));
    TRY(groups_opened(p, t, edits, opens));
    if (*why == LITRYN_AUTHORED_EDIT_CAPABLE && edits->length && !*opens)
    {
        bool made = false;
        TRY(edits_keep(p, edits));
        TRY(name_end_dropped(p, edits, words));
        TRY(words[0] != NONE ? text_become(p, edits, words, ended, &made) : LITRYN_OK);
        *why = made ? *why : LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT;
    }
    return LITRYN_OK;
}

/* The formats chosen, changed one after another of the typed text, each of the text the one before
 * it left. */
static litryn_result formats_change(typed_plan *p)
{
    litryn_live_session *const s = p->s;
    litryn_vector edits;
    litryn_vector bytes;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? text_parse(&p->text) : r;
    for (size_t c = 0; r == LITRYN_OK && c < s->typing_count; ++c)
    {
        const litryn_format_change change = change_of(&s->typing[c]);
        litryn_authored_edit_capability why = LITRYN_AUTHORED_EDIT_CAPABLE;
        for (bool opens = true; r == LITRYN_OK && opens;)
        {
            litryn_format_text t = {0};
            litryn_vector_clear(&edits);
            litryn_vector_clear(&bytes);
            opens = false;
            r = text_words(&p->text, p->at[0], p->at[1], &t);
            why = litryn_live_text_refusal(&t);
            r = r == LITRYN_OK && t.first < t.last
                    ? format_change(p, &change, &t, &edits, &bytes, &why, &opens)
                    : r;
            litryn_format_text_destroy(&t);
        }
        const unsigned char changes = why == LITRYN_AUTHORED_EDIT_CAPABLE && edits.length;
        r = r == LITRYN_OK && s->trying ? litryn_vector_append(&s->trying->changes, &changes, 1)
                                        : r;
        p->refused = p->refused == LITRYN_AUTHORED_EDIT_CAPABLE ? why : p->refused;
    }
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    return r;
}

/* The text typed at `caret` by `edits`, which end it at `end` of the source they make, with the
 * formats chosen. */
static litryn_result plan_make(typed_plan *p, const native_selection *caret, const void *text,
                               size_t length, const litryn_source_edit *edits, size_t count,
                               size_t end, bool put)
{
    size_t start;
    const size_t in = edit_at_place(edits, count, end, &start);
    if (in == NONE)
    {
        p->refused = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        return LITRYN_OK;
    }
    /* A kept wrapper belongs to the source before the insertion. A name's
     * end added for the new characters may go when a format precedes them. */
    const size_t kept = put && p->s->kept_written[0] < end - start ? p->s->kept_written[0] : 0;
    const size_t from = litryn_live_typed_start(edits[in].insert, kept, end - start, text, length);
    p->named = name_end_before((const unsigned char *)edits[in].insert + kept, from - kept);
    p->at[0] = from;
    p->at[1] = end - start;
    litryn_result r = caret_read(p, caret);
    TRY(r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r);
    bool fits = false;
    TRY(r == LITRYN_OK ? runs_make(p, edits, count, in, &fits) : LITRYN_OK);
    if (!fits)
    {
        litryn_vector *const runs = &p->text.runs;
        p->alone = true;
        litryn_vector_clear(runs);
        p->at[0] = TEXT_START + from;
        p->at[1] = TEXT_START + end - start;
        TRY(written_put(runs, text_opens, TEXT_START));
        TRY(written_put(runs, edits[in].insert, edits[in].insert_length));
        TRY(written_put(runs, text_closes, sizeof(text_closes) - 1));
    }
    bool joins;
    TRY(joins_letter(caret, text, length, &joins));
    r = joins ? LITRYN_ERROR_INVALID_ARGUMENT : formats_change(p);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        p->refused = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        r = LITRYN_OK;
    }
    return r;
}

/* What is written ---------------------------------------------------------------------------- */

/* The source's edits that make its text the changed one, in `edits`, what they insert in `bytes`.
 */
static litryn_result source_edits(const typed_plan *p, litryn_vector *edits, litryn_vector *bytes)
{
    const text_run *const run = p->text.runs.data;
    const size_t count = p->text.runs.length;
    size_t at = p->held.body_start;
    size_t from = 0; /* The next edit's bytes. */
    for (size_t i = 1; i < count; ++i)
    {
        const bool last = i + 1 == count; /* What closes the private text. */
        if (run[i].written && !last)
        {
            TRY(litryn_vector_append(bytes, run[i].written, run[i].length));
            continue;
        }
        const size_t start = last ? p->held.body_end : run[i].start;
        const litryn_source_edit edit = {
            .start = at, .delete_length = start - at, .insert_length = bytes->length - from};
        if (edit.delete_length || edit.insert_length)
        {
            TRY(litryn_vector_append(edits, &edit, 1));
        }
        from = bytes->length;
        at = start + run[i].length;
    }
    litryn_source_edit *const all = edits->data;
    from = 0;
    for (size_t i = 0; i < edits->length; ++i)
    {
        all[i].insert = (const unsigned char *)bytes->data + from;
        from += all[i].insert_length;
    }
    return LITRYN_OK;
}

/* The typed text's edits with what was typed as it is changed, where nothing round it is read. */
static litryn_result alone_edits(const typed_plan *p, const litryn_source_edit *typed, size_t count,
                                 size_t in, litryn_vector *edits, litryn_vector *bytes)
{
    TRY(runs_bytes(&p->text, NULL, bytes));
    TRY(litryn_vector_append(edits, typed, count));
    litryn_source_edit *const e = (litryn_source_edit *)edits->data + in;
    e->insert = (const unsigned char *)bytes->data + TEXT_START;
    e->insert_length = bytes->length - TEXT_START - (sizeof(text_closes) - 1);
    return LITRYN_OK;
}

/* The edits made; the general edit's, which write paragraphs again (`rewritten`), only where the
 * source they leave holds no more problems than it does now: where it holds some, those stand in
 * the way and Source mends them. */
static litryn_result edits_made(litryn_live_session *s, litryn_live_edit_target id,
                                const native_selection *caret, const litryn_source_edit *edits,
                                size_t count, bool rewritten, bool typed,
                                const litryn_authored_edit_post_selection *post,
                                litryn_live_update *out)
{
    const litryn_authored_edit_selection at = caret->source;
    if (typed && rewritten && !litryn_live_line_alone(caret))
    {
        TRY(litryn_forward_typed_edits(
            &caret->owner->edits, litryn_render_frame_semantics(caret->owner->frame), s->source,
            s->syntax, document_authored(s), caret->target,
            litryn_native_capture_default_limits().targets, edits, count));
        /* A trial leaves no tree behind. When this exact insertion can only extend one raw
         * leaf, its body and surrounding syntax already stand. The commit still prepares the
         * full revision once. Verification reads each trial independently. */
        if (s->trying && s->trying->insertion && s->state.derived &&
            s->policy.native->publication_reuse != LITRYN_PUBLICATION_REUSE_VERIFY && count == 1 &&
            edits->start == at.start && !litryn_revision_problems(s->syntax, s->authored) &&
            litryn_edit_stays_in_prose(s->source, s->syntax, edits))
        {
            rewritten = false;
        }
    }
    bool parses = true;
    TRY(rewritten ? litryn_live_planned_admits(s, NULL, edits, count, &parses) : LITRYN_OK);
    if (!parses && litryn_revision_problems(s->syntax, s->authored))
    {
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_PROBLEM;
        s->refusal_start = at.start;
        s->refusal_length = at.length;
    }
    if (!parses)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!s->trying)
    {
        return litryn_live_apply(s, id.epoch, id.revision, edits, count, out);
    }
    /* Stop after the same checks a commit passes. A separate input can join
     * only where the caret ends one insertion in that very text. The
     * intermediate steps all return to the side after the text just written. */
    litryn_live_typed_trial *t = s->trying;
    *out = (litryn_live_update){.revision = id.revision};
    if (t->insertion && !at.length && count == 1 && !edits->delete_length && edits->insert_length &&
        !post->length && post->kind == LITRYN_AUTHORED_EDIT_POST_TEXT &&
        post->start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
        post->start == edits->start + edits->insert_length)
    {
        TRY(litryn_vector_append(&t->text, edits->insert, edits->insert_length));
        t->at = edits->start;
        t->planned = true;
    }
    return LITRYN_OK;
}

static litryn_result plan_apply(typed_plan *p, litryn_live_edit_target id,
                                const native_selection *caret, const litryn_source_edit *typed,
                                size_t count, bool rewritten,
                                litryn_authored_edit_post_selection *post, litryn_live_update *out)
{
    static const size_t all[2] = {0, SIZE_MAX};
    litryn_live_session *const s = p->s;
    litryn_vector edits;
    litryn_vector bytes;
    litryn_vector joined = {0};
    litryn_source_edit whole;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    size_t start = p->held.body_start;
    if (r == LITRYN_OK && p->alone)
    {
        const size_t in = edit_at_place(typed, count, post->start, &start);
        r = alone_edits(p, typed, count, in, &edits, &bytes);
    }
    else if (r == LITRYN_OK)
    {
        r = source_edits(p, &edits, &bytes);
    }
    const size_t first = start + place_with(&p->text, p->at[0], true, all) - TEXT_START;
    const size_t end = start + place_with(&p->text, p->at[1], false, all) - TEXT_START;
    const litryn_source_edit *e = edits.data;
    size_t writes = edits.length;
    if (r == LITRYN_OK && p->opened && writes > 1)
    {
        /* One edit, so that what is typed next goes on in its Undo step. */
        r = litryn_vector_init(&joined, s->allocator, 1, 1);
        r = r == LITRYN_OK
                ? litryn_edits_join(s->source, s->state.revision, e, writes, &joined, &whole)
                : r;
        e = &whole;
        writes = 1;
    }
    if (r == LITRYN_OK && writes > s->policy.edits)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    s->kept_written[0] = s->kept_written[1] = 0;
    if (r == LITRYN_OK && writes == 1 && first >= e->start && end <= e->start + e->insert_length)
    {
        s->kept_written[0] = first - e->start;
        s->kept_written[1] = e->start + e->insert_length - end;
    }
    r = r == LITRYN_OK ? edits_made(s, id, caret, e, writes, rewritten, true, post, out) : r;
    if (r == LITRYN_OK && out->committed)
    {
        post->start = end;
        post->start_affinity = post->end_affinity =
            p->ended ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : post->start_affinity;
    }
    litryn_vector_destroy(&joined);
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    return r;
}

/* What is tried ------------------------------------------------------------------------------ */

/* The source of the list, table or row round the caret that is outermost, which is read whole to
 * be shown: an item's look can follow from its place there. */
static void parts_within(const typed_plan *p, size_t within[2])
{
    const litryn_format_scope *const scopes = p->held.scopes.data;
    for (size_t k = litryn_format_scope_holding(&p->held, p->place.start); k != NONE;
         k = scopes[k].parent)
    {
        if (scopes[k].kind == LITRYN_FORMAT_PART)
        {
            within[0] = scopes[k].start;
            within[1] = scopes[k].end;
        }
    }
}

/* The commands round the byte `at` of the text, those that stand in the source as they do there by
 * the contexts `inside` them. */
static litryn_result rounds_put(const typed_plan *p, const size_t within[2], const size_t *inside,
                                const litryn_format_text *t, size_t at, litryn_vector *out)
{
    const typed_text *const x = &p->text;
    const litryn_format_scope *const scopes = t->scopes.data;
    const litryn_format_scope *const was = p->held.scopes.data;
    bool stands = !p->alone;
    size_t outer = NONE; /* The source's command round the next. */
    for (size_t k = 0; k < t->scopes.length; ++k)
    {
        if (at < scopes[k].open_end || at > scopes[k].close)
        {
            continue;
        }
        const size_t held = stands ? scope_held(x, &scopes[k], true) : NONE;
        stands = held != NONE && was[held].parent == outer;
        outer = held;
        const size_t start = place_with(x, scopes[k].start, true, within);
        const litryn_live_typed_round round = {.start = start,
                                               .open_end =
                                                   start + (scopes[k].open_end - scopes[k].start),
                                               .end = place_with(x, scopes[k].end, false, within),
                                               .context = stands ? inside[held] : SIZE_MAX,
                                               .part = scopes[k].kind == LITRYN_FORMAT_PART};
        TRY(litryn_vector_append(out, &round, 1));
    }
    return LITRYN_OK;
}

/* The trial's text, of the typed letter `x` as it stands there. */
static litryn_result trial_fill(typed_plan *p, litryn_live_typed_trial *out)
{
    litryn_live_session *const s = p->s;
    const typed_text *const x = &p->text;
    const size_t end = p->at[1];
    size_t within[2] = {0, 0};
    out->planned = true;
    out->refused = p->refused;
    out->context = p->context;
    if (!x->authored)
    {
        return LITRYN_OK;
    }
    parts_within(p, within);
    TRY(runs_bytes(x, within, &out->text));
    out->at = place_with(x, end, false, within) - 1;
    const size_t size = (p->held.scopes.length + 1) * sizeof(size_t);
    size_t *inside;
    TRY(litryn_allocate(s->allocator, size, _Alignof(size_t), (void **)&inside));
    litryn_format_text t = {0};
    litryn_result r = p->alone ? LITRYN_OK
                               : litryn_live_text_contexts(s, &p->place, &p->held, p->context,
                                                           inside, &out->context);
    r = r == LITRYN_OK ? text_words(x, end - 1, end, &t) : r;
    r = r == LITRYN_OK ? rounds_put(p, within, inside, &t, end - 1, &out->rounds) : r;
    litryn_format_text_destroy(&t);
    litryn_deallocate(s->allocator, inside, size, _Alignof(size_t));
    return r;
}

/* The session's edits ------------------------------------------------------------------------ */

/* What an edit left the caret (EDITING "Formats an edit leaves") written round the text typed
 * there, which one of `edits` ends at `post`; what that then inserts is in `bytes`. Not in literal
 * text, which takes characters alone, nor round a mark that is the letter's before it: *put. */
static litryn_result kept_put(litryn_live_session *s, const native_selection *caret,
                              const void *text, size_t length, litryn_vector *edits,
                              litryn_authored_edit_post_selection *post, litryn_vector *bytes,
                              bool *put)
{
    const unsigned char *const style = s->kept.style.data;
    const size_t at = caret->source.start;
    size_t start;
    bool joins;
    bool literal;
    *put = false;
    const size_t in = edit_at_place(edits->data, edits->length, post->start, &start);
    TRY(joins_letter(caret, text, length, &joins));
    TRY(litryn_general_edit_in_literal(s->allocator, s->source, s->state.revision, s->syntax, at,
                                       at, &literal));
    if (in == NONE || joins || literal)
    {
        return LITRYN_OK;
    }
    litryn_source_edit *const e = (litryn_source_edit *)edits->data + in;
    const unsigned char *const insert = e->insert;
    const size_t end = post->start - start;
    const size_t from = litryn_live_typed_start(insert, 0, end, text, length);
    /* A name's end written for the text goes where the command that now follows it needs none. */
    const size_t ends = name_end_before(insert, from);
    const bool drops =
        ends == sizeof(LITRYN_EDIT_NAME_END) - 1 && !litryn_edit_name_needs_end(style[0], style[1]);
    const size_t before = from - (drops ? ends : 0);
    const size_t closers = s->kept.style.length - s->kept.open;
    TRY(litryn_vector_append(bytes, insert, before));
    TRY(litryn_vector_append(bytes, style, s->kept.open));
    TRY(litryn_vector_append(bytes, insert + from, end - from));
    TRY(litryn_vector_append(bytes, style + s->kept.open, closers));
    TRY(litryn_vector_append(bytes, insert + end, e->insert_length - end));
    s->kept_written[0] = before + s->kept.open;
    s->kept_written[1] = closers + e->insert_length - end;
    post->start = start + before + s->kept.open + (end - from);
    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    e->insert = bytes->data;
    e->insert_length = bytes->length;
    *put = true;
    return LITRYN_OK;
}

litryn_result litryn_live_typed_apply(litryn_live_session *s, litryn_live_edit_target id,
                                      const native_selection *caret, const void *text,
                                      size_t length, const litryn_source_edit *edits, size_t count,
                                      bool rewritten, litryn_authored_edit_post_selection *post,
                                      litryn_live_update *out)
{
    typed_plan p;
    litryn_source_edit parted; /* The edits as one with what the breaks in the text make. */
    litryn_vector parted_bytes = {0};
    litryn_vector kept = {0}; /* What is typed with the formatting kept for it. */
    litryn_vector beside;     /* The edits with what they change beside them. */
    const bool typed = length && !caret->source.length;
    bool put = false;
    TRY(litryn_vector_init(&beside, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_append(&beside, edits, count);
    /* Enter over a selection leaves the formats of a break, even if it deleted a whole
     * wrapper that would stay after Cut (a nobreak, for example). */
    if (r == LITRYN_OK && !s->breaking && !length && count == 1)
    {
        r = litryn_live_kept_deleted(s, caret->source, edits);
    }
    r = r == LITRYN_OK && count ? litryn_live_beside_kept(s, caret, &beside, post) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&kept, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK && typed && s->keep && s->keep == s->kept.revision
            ? kept_put(s, caret, text, length, &beside, post, &kept, &put)
            : r;
    edits = beside.data;
    count = beside.length;
    if (r == LITRYN_OK && s->parting)
    {
        r = litryn_live_breaks_part(s, text, length, edits, count, post, &parted_bytes, &parted);
        edits = &parted;
        count = 1;
        rewritten = true;
        s->kept_written[0] = s->kept_written[1] = 0; /* What was typed is all of that edit. */
    }
    if (r == LITRYN_OK && (s->parting || s->breaking) &&
        post->kind != LITRYN_AUTHORED_EDIT_POST_TEXT)
    {
        r = litryn_live_kept_past(s, caret->source.start, put);
    }
    const bool insertion = s->trying && s->trying->insertion;
    const bool planned = r == LITRYN_OK && typed && !insertion && (s->typing_count || s->trying);
    if (planned)
    {
        const unsigned char changes = put;
        r = plan_start(&p, s);
        r = r == LITRYN_OK && s->trying && s->keep
                ? litryn_vector_append(&s->trying->changes, &changes, 1)
                : r;
        r = r == LITRYN_OK ? plan_make(&p, caret, text, length, edits, count, post->start, put) : r;
    }
    if (r == LITRYN_OK && s->trying && !insertion)
    {
        *out = (litryn_live_update){.revision = id.revision};
        r = planned ? trial_fill(&p, s->trying) : LITRYN_OK;
    }
    else if (r == LITRYN_OK)
    {
        r = planned && p.made ? plan_apply(&p, id, caret, edits, count, rewritten, post, out)
                              : edits_made(s, id, caret, edits, count, rewritten, typed, post, out);
    }
    litryn_live_kept_made(s, r == LITRYN_OK && out->committed);
    s->kept_written[0] = s->kept_written[1] = 0;
    if (planned)
    {
        plan_destroy(&p);
    }
    litryn_vector_destroy(&parted_bytes);
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&beside);
    return r;
}
