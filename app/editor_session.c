#include "editor_session.h"
#include "authored_edit.h"
#include "command_manifest.h"
#include "document_config.h"
#include "document_literals.h"
#include "editor_session_internal.h"
#include "library.h"
#include "litryn/vector.h"
#include "lowering_problems.h"
#include "presentation_value.h"
#include "problem_words.h"
#include "semantic_flow.h"
#include "unicode_word.h"
#include <stdio.h>
#include <string.h>

/* The store of past receipts, for lost-response replay; a single command has no size bound. */
#define LITRYN_EDITOR_ACK_BYTES 4194304u

typedef struct preparation
{
    litryn_source_history_entry *entry;
    litryn_editor_snapshot next;
    bool typed;   /* A typed insertion: the run stands at typing_end, typing_state. */
    bool deleted; /* A typed deletion: the run's newest step deleted, standing at typing_end. */
    size_t typing_end;
    typing_state typing_state;
} preparation;

static void checkpoint_clear(checkpoint *p)
{
    litryn_source_text_drop(p->text);
    *p = (checkpoint){0};
}

static litryn_result export_snapshot(litryn_editor_session *s, litryn_u64 *out)
{
    if (s->snapshot_sequence == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    checkpoint_clear(&s->pending_export);
    s->pending_export = (checkpoint){litryn_source_text_hold(s->text), ++s->snapshot_sequence,
                                     litryn_live_get(s->live).revision};
    *out = s->snapshot_sequence;
    return LITRYN_OK;
}

static litryn_result mark_snapshot(litryn_editor_session *s, litryn_u64 token, bool saved)
{
    if (!token || token != s->pending_export.token)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    checkpoint *destination = saved ? &s->saved : &s->exported;
    checkpoint_clear(destination);
    *destination = s->pending_export;
    s->pending_export = (checkpoint){0};
    litryn_source_history_settle(s->history);
    return LITRYN_OK;
}

static bool same_text(const litryn_source_text *a, const litryn_source_text *b)
{
    return a == b || (a->length == b->length && !memcmp(a->bytes, b->bytes, a->length));
}

litryn_editor_checkpoint_info litryn_editor_session_checkpoints(const litryn_editor_session *s)
{
    if (!s)
    {
        return (litryn_editor_checkpoint_info){0};
    }
    return (litryn_editor_checkpoint_info){
        .saved = s->saved.token && same_text(s->saved.text, s->text),
        .exported = s->exported.token && same_text(s->exported.text, s->text),
        .saved_revision = s->saved.revision,
        .exported_revision = s->exported.revision,
        .storage_bytes = (s->saved.token ? s->saved.text->length + 1 : 0) +
                         (s->exported.token ? s->exported.text->length + 1 : 0) +
                         (s->pending_export.token ? s->pending_export.text->length + 1 : 0)};
}

/* What the pages show in the place of a problem of code `code` at `origin`: the text holding it as
 * it is written, else what its class says, which for a problem of text no page holds is nothing.
 * NONE for a warning, and while no page shows this revision. */
static litryn_problem_class what_stands(const litryn_editor_session *s, size_t code,
                                        litryn_authored_origin origin)
{
    const litryn_problem_class named = litryn_problem_class_of((unsigned)code);
    if (named == LITRYN_PROBLEM_CLASS_NONE || !litryn_live_composed(s->live))
    {
        return LITRYN_PROBLEM_CLASS_NONE;
    }
    if (litryn_live_stands_as_written(s->live, origin))
    {
        return LITRYN_PROBLEM_CLASS_TEXT;
    }
    return named == LITRYN_PROBLEM_CLASS_TEXT ? LITRYN_PROBLEM_CLASS_NONE : named;
}

/* A problem as one of the lists has it: where it is, in whichever file, the node a syntax problem
 * names (LITRYN_SYNTAX_NONE for any other), and what the list of problems says of it. */
typedef struct found_problem
{
    litryn_authored_origin origin;
    size_t node;
    litryn_editor_problem said;
} found_problem;

/* Places `f` in the text the editor shows, in an included file at the \include leading to it, and
 * says what stands there. False where its bytes have no place in that text: it is not listed. */
static bool place_problem(const litryn_editor_session *s, found_problem *f)
{
    litryn_editor_problem *const p = &f->said;
    const litryn_u64 revision = litryn_live_get(s->live).revision;
    const litryn_library_book *const book = litryn_live_book(s->live);
    const bool included = litryn_library_book_file(book, f->origin) != NULL;
    const litryn_authored_origin at =
        included ? litryn_library_book_place(book, f->origin) : f->origin;
    if ((f->origin.source_entry && !included) || at.start > s->text->length ||
        at.length > s->text->length - at.start ||
        litryn_source_projection_to_utf16(s->projection, revision, at.start, &p->from) !=
            LITRYN_OK ||
        litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length, &p->to) !=
            LITRYN_OK)
    {
        return false;
    }
    const size_t command =
        litryn_authored_command_about(litryn_live_syntax(s->live), f->node, at.start);
    if (command == SIZE_MAX || litryn_source_projection_to_utf16(s->projection, revision, command,
                                                                 &p->command) != LITRYN_OK)
    {
        p->command = SIZE_MAX;
    }
    p->stands = p->stands ? p->stands : what_stands(s, p->code, f->origin);
    p->source_start = included ? SIZE_MAX : at.start;
    return true;
}

/* The lists that make the list of problems, one after another. */
enum
{
    PROBLEMS_OF_SYNTAX,
    PROBLEMS_LOWERED,  /* What lowering located in the text, each standing in where it is (LANGUAGE
                          "Problems and their stand-ins"). */
    PROBLEMS_COMPOSED, /* What the graph left out and composition stood in to compose the rest. */
    PROBLEMS_REFUSING, /* What refused the whole document. */
    PROBLEMS_OF_MEANING,
    PROBLEMS_WARNED, /* Last, by their own code range: they never block (LANGUAGE §12). */
    PROBLEM_LISTS
};

/* Whether a later stage's problem is one lowering located: it says nothing new. They are gathered
 * for the first asked of; without memory for them the list says such a problem twice. */
static bool said_before(const litryn_editor_session *s, litryn_editor_problem_cursor *c,
                        litryn_publishing_hint hint, litryn_authored_origin origin)
{
    if (!c->gathered)
    {
        c->gathered = true;
        if (litryn_vector_init(&c->located, s->allocator, sizeof(litryn_lowering_problem),
                               _Alignof(litryn_lowering_problem)) == LITRYN_OK)
        {
            (void)litryn_lowering_gather(litryn_live_authored(s->live), &c->located);
        }
    }
    return litryn_lowering_found(&c->located, hint, origin);
}

/* Problem `i` of the composed ones: false for one that is not to be told. */
static bool composed_problem(const litryn_editor_session *s, litryn_editor_problem_cursor *c,
                             size_t i, found_problem *out)
{
    const litryn_publishing_problem *found = litryn_live_composed_problem(s->live, i);
    out->origin = found->origin;
    out->said =
        (litryn_editor_problem){.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)found->hint,
                                .marked = found->marked,
                                .page = found->mark_page,
                                .frame = found->mark_frame,
                                .option = found->option};
    memcpy(out->said.box, found->mark, sizeof(out->said.box));
    return litryn_publishing_problem_told(found) &&
           (litryn_library_book_file(litryn_live_book(s->live), found->origin) ||
            !said_before(s, c, found->hint, found->origin));
}

/* Reads the next problem of the cursor's list into *out, *told whether it is to be listed: false
 * past the list's last. */
static bool next_problem(const litryn_editor_session *s, const litryn_live_report *report,
                         litryn_editor_problem_cursor *c, found_problem *out, bool *told)
{
    const bool current = report && report->revision == litryn_live_get(s->live).revision;
    const size_t i = c->next++;
    *out = (found_problem){.node = LITRYN_SYNTAX_NONE};
    *told = true;
    switch (c->list)
    {
        case PROBLEMS_OF_SYNTAX:
        {
            const litryn_syntax_tree *syntax = litryn_live_syntax(s->live);
            litryn_syntax_diagnostic found;
            if (i >= litryn_syntax_tree_diagnostic_count(syntax))
            {
                return false;
            }
            *told = litryn_syntax_tree_diagnostic(syntax, i, &found) == LITRYN_OK;
            if (*told)
            {
                out->origin =
                    (litryn_authored_origin){.start = found.start, .length = found.length};
                out->node = found.node;
                out->said.code = (size_t)found.code;
            }
            return true;
        }
        case PROBLEMS_LOWERED:
        {
            litryn_lowering_problem found;
            if (!i)
            {
                c->lowering = litryn_lowering_problems(litryn_live_authored(s->live));
            }
            if (!litryn_lowering_next(&c->lowering, &found))
            {
                return false;
            }
            *told = !found.origin.source_entry;
            out->origin = found.origin;
            out->said.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)found.hint;
            return true;
        }
        case PROBLEMS_COMPOSED:
            if (i >= litryn_live_composed_problem_count(s->live))
            {
                return false;
            }
            *told = composed_problem(s, c, i, out);
            return true;
        case PROBLEMS_REFUSING:
            if (i || !current || !report->native_has_origin)
            {
                return false;
            }
            out->origin = (litryn_authored_origin){.start = report->native_origin_start,
                                                   .length = report->native_origin_length};
            out->said = (litryn_editor_problem){
                .code = report->publishing_hint != LITRYN_PUBLISHING_HINT_NONE
                            ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)report->publishing_hint
                            : 1000 + (size_t)report->phase,
                .stands = LITRYN_PROBLEM_CLASS_DOCUMENT};
            *told = !said_before(s, c, report->publishing_hint,
                                 (litryn_authored_origin){.start = report->native_origin_start});
            return true;
        case PROBLEMS_OF_MEANING:
        {
            /* Without the report, the current composition's, as preflight and export ask
             * (has_problem). */
            size_t count = 0;
            const litryn_semantic_issue *issues = litryn_live_composed_issues(s->live, &count);
            if (report)
            {
                issues = current ? report->semantic_issues : NULL;
                count = issues ? report->semantic_issue_count : 0;
            }
            if (i >= count)
            {
                return false;
            }
            const litryn_semantic_issue *issue = &issues[i];
            out->origin = issue->origin;
            out->said.code = litryn_semantic_issue_code(issue);
            out->said.said = issue->kind == LITRYN_SEMANTIC_CALL_IN_ERROR && issue->label[0]
                                 ? issue->label
                                 : NULL;
            return true;
        }
        default:
            if (!current || i >= report->warning_count)
            {
                return false;
            }
            out->origin = report->warnings[i].origin;
            out->said.code = LITRYN_PUBLISHING_WARNING_BASE + (size_t)report->warnings[i].kind;
            return true;
    }
}

size_t litryn_editor_session_problems_from(const litryn_editor_session *s,
                                           const litryn_live_report *report,
                                           litryn_editor_problem_cursor *from,
                                           litryn_editor_problem *out, size_t capacity)
{
    if (!s || !out)
    {
        return 0;
    }
    litryn_editor_problem_cursor start = {0};
    litryn_editor_problem_cursor *const c = from ? from : &start;
    size_t count = 0;
    while (count < capacity && c->list < PROBLEM_LISTS)
    {
        found_problem found;
        bool told;
        if (!next_problem(s, report, c, &found, &told))
        {
            ++c->list;
            c->next = 0;
        }
        else if (told && place_problem(s, &found))
        {
            out[count++] = found.said;
        }
    }
    litryn_editor_problem_cursor_end(&start);
    return count;
}

void litryn_editor_problem_cursor_end(litryn_editor_problem_cursor *c)
{
    litryn_vector_destroy(&c->located);
    *c = (litryn_editor_problem_cursor){.list = PROBLEM_LISTS};
}

litryn_allocator litryn_editor_session_allocator(const litryn_editor_session *s)
{
    return s->allocator;
}

litryn_result litryn_editor_session_problem_note(const litryn_editor_session *s,
                                                 const litryn_editor_problem *problem,
                                                 litryn_spelling *out)
{
    if (!s || !problem || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (problem->said)
    {
        return litryn_spelling_add(out, problem->said);
    }
    /* The document's names are not read for it, which every letter would pay for. */
    const litryn_language_view view = {.allocator = s->allocator,
                                       .source = litryn_live_source(s->live),
                                       .syntax = litryn_live_syntax(s->live)};
    return litryn_problem_note(&view, litryn_live_graph(s->live), (unsigned)problem->code,
                               problem->source_start, problem->option, out);
}

static void discard(litryn_editor_session *s, preparation *p)
{
    if (!p)
    {
        return;
    }
    litryn_source_history_discard(p->entry);
    litryn_editor_snapshot_drop(p->next.projection, p->next.text);
    litryn_deallocate(s->allocator, p, sizeof(*p), _Alignof(preparation));
}

/* A book transaction's other files, owned by its history entry: each file's path,
 * the SHA-256 of its bytes before and after the step, and its edits with their inverse. */
typedef struct book_part
{
    const char *path; /* Held in its step's paths. */
    unsigned char before[32];
    unsigned char after[32];
    litryn_source_history_entry *edits;
} book_part;

typedef struct book_step
{
    litryn_allocator allocator;
    size_t count;    /* Parts filled. */
    size_t capacity; /* Parts allocated. */
    book_part *parts;
    litryn_held_text paths; /* The parts' paths, whole. */
} book_step;

static void book_step_release(void *data)
{
    book_step *step = data;
    if (!step)
    {
        return;
    }
    for (size_t i = 0; i < step->count; ++i)
    {
        litryn_source_history_discard(step->parts[i].edits);
    }
    if (step->parts)
    {
        litryn_deallocate(step->allocator, step->parts, step->capacity * sizeof(book_part),
                          _Alignof(book_part));
    }
    litryn_held_text_destroy(&step->paths);
    litryn_deallocate(step->allocator, step, sizeof(*step), _Alignof(book_step));
}

static litryn_result book_step_make(litryn_allocator allocator,
                                    const litryn_live_file_change *files, size_t count,
                                    book_step **out, size_t *bytes)
{
    book_step *step = NULL;
    litryn_result r = count > SIZE_MAX / sizeof(book_part) ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(allocator, sizeof(*step), _Alignof(book_step), (void **)&step);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    *step = (book_step){.allocator = allocator};
    litryn_held_text_init(&step->paths, allocator);
    r = litryn_allocate(allocator, count * sizeof(book_part), _Alignof(book_part),
                        (void **)&step->parts);
    step->capacity = r == LITRYN_OK ? count : 0;
    size_t total = sizeof(*step) + count * sizeof(book_part);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_live_file_change *f = files + i;
        book_part *part = step->parts + i;
        *part = (book_part){0};
        ++step->count;
        r = f->path && f->path[0] ? litryn_held_text_copy(&step->paths, f->path, &part->path)
                                  : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r != LITRYN_OK)
        {
            break;
        }
        memcpy(part->before, f->before, sizeof(part->before));
        memcpy(part->after, f->after, sizeof(part->after));
        r = litryn_source_history_entry_create(allocator, f->source,
                                               litryn_source_revision(f->source), f->edits,
                                               f->count, &part->edits);
        if (r == LITRYN_OK && !part->edits)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT; /* A file a step names changes. */
        }
        total += litryn_source_history_entry_storage(part->edits);
    }
    total += litryn_held_text_bytes(&step->paths);
    if (r != LITRYN_OK)
    {
        book_step_release(step);
        return r;
    }
    *out = step;
    *bytes = total;
    return LITRYN_OK;
}

/* The bytes of a space as the source spells one, at the start of `bytes`: itself, or \space with
 * its name ended or not; zero for none. */
static size_t space_spelled(const unsigned char *bytes, size_t length)
{
    static const char spelled[] = "\\space" LITRYN_EDIT_NAME_END;
    const size_t whole = sizeof(spelled) - 1;
    const size_t bare = whole - (sizeof(LITRYN_EDIT_NAME_END) - 1);
    return length && bytes[0] == ' '                           ? 1
           : length >= whole && !memcmp(bytes, spelled, whole) ? whole
           : length >= bare && !memcmp(bytes, spelled, bare)   ? bare
                                                               : 0;
}

/* A typed insertion's Undo steps (EDITOR_APP "Typing and Undo"): it joins the run's newest step
 * when it continues the run (the same run, nothing else since, starting where the run's text
 * ends), and a letter typed after a space or punctuation that followed a letter opens a step of
 * its own. A word typed after the run's spaces may spell these anew (EDITING "Literal spaces") and
 * goes on in their step. Cuts fall in the insertion where the typed text's scalars stand: its own
 * bytes, a mark the source escapes or a space spelled \space (its name ended or not); an insertion
 * spelled otherwise is not cut, and then joins nothing if it would be. Past the history's limits
 * the edit is one step of its own. */
static litryn_result typed_prepare(litryn_editor_session *s, const litryn_source *source,
                                   const litryn_source_edit *edit, size_t *end, typing_state *state,
                                   litryn_source_history_entry **out)
{
    const litryn_source_history_info info = litryn_source_history_get(s->history);
    bool join = s->typing_run == s->typing && info.content == s->typing_content && info.cursor &&
                info.cursor == info.steps && !s->typing_deleted && edit->start <= s->typing_end &&
                edit->delete_length == s->typing_end - edit->start;
    if (s->typed_length >= SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    /* Formatting written round the typed text (litryn_live_typing_formats). The text stands between
     * its headers and closers, and the run goes on inside them. */
    size_t open = 0;
    size_t close = 0;
    if (s->command == LITRYN_EDITOR_VISUAL_EDIT)
    {
        litryn_live_kept_spelling(s->live, &open, &close);
        if (open > edit->insert_length || close > edit->insert_length - open)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    size_t *cuts = NULL;
    litryn_result r = litryn_allocate(s->allocator, (s->typed_length + 1) * sizeof(size_t),
                                      _Alignof(size_t), (void **)&cuts);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const unsigned char *insert = (const unsigned char *)edit->insert + open;
    const size_t inserted = edit->insert_length - open - close;
    size_t respelled = 0;
    if (join && edit->delete_length)
    {
        size_t width;
        do
        {
            width = space_spelled(insert + respelled, inserted - respelled);
            respelled += width;
        } while (width);
        /* A space already in the source can stand before the letters, outside the span
         * which takes the typing formats. */
        join = (respelled || space_spelled(edit->insert, open)) && s->typed_length &&
               s->typed[0] != ' ';
    }
    typing_state at = join ? s->typing_state : TYPING_START;
    size_t count = 0;
    bool aligned = true;
    bool opens = false; /* A letter after an ended word, which opens a step. */
    size_t b = respelled;
    for (size_t t = 0; t < s->typed_length;)
    {
        bool letter = false;
        const size_t n = litryn_unicode_word_typed(s->typed + t, s->typed_length - t, &letter);
        if (!n)
        {
            aligned = false;
            break;
        }
        if (letter && at == TYPING_ENDED)
        {
            opens = true;
            if (b > respelled)
            {
                cuts[count++] = open + b;
            }
            else
            {
                join = false;
            }
        }
        at = letter ? TYPING_WORD : at == TYPING_WORD ? TYPING_ENDED : at;
        if (aligned && n <= inserted - b && !memcmp(insert + b, s->typed + t, n))
        {
            b += n;
        }
        else if (aligned && n == 1 && inserted - b >= 2 && insert[b] == '\\' &&
                 insert[b + 1] == s->typed[t])
        {
            b += 2;
        }
        else if (aligned && s->typed[t] == ' ' && space_spelled(insert + b, inserted - b))
        {
            b += space_spelled(insert + b, inserted - b);
        }
        else
        {
            aligned = false;
        }
        t += n;
    }
    if (!aligned || b != inserted)
    {
        count = 0;
        join = join && !opens;
    }
    const litryn_u64 revision = litryn_source_revision(source);
    r = litryn_source_history_prepare_typed(s->history, source, revision, edit,
                                            (unsigned)s->command, join, cuts, count,
                                            count ? close : 0, out);
    if ((r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_INVALID_ARGUMENT) && (join || count))
    {
        r = litryn_source_history_prepare(s->history, source, revision, edit, 1,
                                          (unsigned)s->command, out);
    }
    litryn_deallocate(s->allocator, cuts, (s->typed_length + 1) * sizeof(size_t), _Alignof(size_t));
    *end = edit->start + open + inserted;
    *state = at;
    return r;
}

static litryn_result prepare(void *user, const litryn_source *source,
                             const litryn_source_edit *edits, size_t count,
                             const litryn_live_file_change *files, size_t file_count, void **out)
{
    litryn_editor_session *s = user;
    litryn_source_history_entry *entry = NULL;
    const bool replay = s->command == LITRYN_EDITOR_UNDO || s->command == LITRYN_EDITOR_REDO ||
                        s->command == LITRYN_EDITOR_PARAGRAPH_LEAVE;
    litryn_result r = LITRYN_OK;
    bool typed = false;
    bool deleted = false;
    size_t typing_end = 0;
    typing_state state = TYPING_START;
    if (!replay)
    {
        book_step *step = NULL;
        size_t step_bytes = 0;
        if (file_count)
        {
            r = book_step_make(s->allocator, files, file_count, &step, &step_bytes);
        }
        typed = s->typing && !s->deleting && count == 1 && !step && edits[0].insert_length;
        /* Backspace or Delete held: a deletion continuing the run's deletions joins its step. */
        deleted = s->typing && s->deleting && count == 1 && !step && !edits[0].insert_length &&
                  edits[0].delete_length;
        const litryn_source_history_info info = litryn_source_history_get(s->history);
        const size_t *cuts = NULL;
        size_t cut_count = 0;
        if (r == LITRYN_OK && s->command == LITRYN_EDITOR_VISUAL_EDIT)
        {
            r = litryn_live_input_history(s->live, edits, count, &cuts, &cut_count);
        }
        if (r == LITRYN_OK && cut_count)
        {
            r = step ? LITRYN_ERROR_INVALID_ARGUMENT
                     : litryn_source_history_prepare_typed(
                           s->history, source, litryn_source_revision(source), edits,
                           (unsigned)s->command, false, cuts, cut_count, 0, &entry);
        }
        else if (r == LITRYN_OK && typed)
        {
            r = typed_prepare(s, source, edits, &typing_end, &state, &entry);
        }
        else if (r == LITRYN_OK && deleted && s->typing_run == s->typing && s->typing_deleted &&
                 info.content == s->typing_content && edits[0].start <= s->typing_end &&
                 s->typing_end - edits[0].start <= edits[0].delete_length)
        {
            r = litryn_source_history_prepare_deleted(s->history, source,
                                                      litryn_source_revision(source), edits,
                                                      (unsigned)s->command, &entry);
            if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                r = litryn_source_history_prepare(s->history, source,
                                                  litryn_source_revision(source), edits, 1,
                                                  (unsigned)s->command, &entry);
            }
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_source_history_prepare_attached(
                s->history, source, litryn_source_revision(source), edits, count,
                (unsigned)s->command, step, step_bytes, step ? book_step_release : NULL, &entry);
        }
        if (r != LITRYN_OK)
        {
            book_step_release(step); /* Kept by the caller on failure. */
        }
        if (r != LITRYN_OK || !entry)
        {
            if (r == LITRYN_OK)
            {
                *out = NULL;
            }
            return r;
        }
    }
    if (litryn_source_revision(source) == UINT64_MAX)
    {
        litryn_source_history_discard(entry);
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    r = litryn_allocate(s->allocator, sizeof(preparation), _Alignof(preparation), &memory);
    if (r != LITRYN_OK)
    {
        litryn_source_history_discard(entry);
        return r;
    }
    preparation *p = memory;
    *p = (preparation){.entry = entry,
                       .typed = typed,
                       .deleted = deleted,
                       .typing_end = deleted ? edits[0].start : typing_end,
                       .typing_state = state};
    r = litryn_editor_snapshot_prepare(s, source, edits, count, &p->next);
    if (r != LITRYN_OK)
    {
        discard(s, p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

static void finish(void *user, void *ticket, bool committed)
{
    litryn_editor_session *s = user;
    preparation *p = ticket;
    if (committed && p)
    {
        if (s->command == LITRYN_EDITOR_UNDO || s->command == LITRYN_EDITOR_REDO)
        {
            litryn_source_history_replay_accept(s->history, s->command == LITRYN_EDITOR_REDO);
        }
        else if (s->command == LITRYN_EDITOR_PARAGRAPH_LEAVE)
        {
            litryn_source_history_withdraw_accept(s->history, s->withdrawn);
        }
        else
        {
            litryn_source_history_accept(s->history, p->entry);
            p->entry = NULL;
        }
        /* A typed insertion leaves its run open where its text ends, a typed deletion where it
         * deleted; any other change closes it. */
        s->typing_run = p->typed || p->deleted ? s->typing : 0;
        s->typing_deleted = p->deleted;
        s->typing_content = litryn_source_history_get(s->history).content;
        s->typing_end = p->typing_end;
        s->typing_state = p->typing_state;
        litryn_editor_snapshot_drop(s->projection, s->text);
        s->patch = p->next.patch;
        s->projection = p->next.projection;
        s->text = p->next.text;
        p->next.projection = NULL;
        p->next.text = NULL;
        litryn_live_source_adopt(s->live, s->text);
    }
    discard(s, p);
}

litryn_result litryn_editor_session_create_with_files(litryn_allocator allocator,
                                                      litryn_u64 document,
                                                      const litryn_live_policy *policy,
                                                      const void *bytes, size_t length,
                                                      const litryn_live_file *files, size_t count,
                                                      size_t *refused, litryn_editor_session **out)
{
    if (refused)
    {
        *refused = SIZE_MAX;
    }
    if (!out || !policy || !document || !litryn_allocator_is_valid(allocator) ||
        (!bytes && length) || policy->commit.prepare || policy->commit.finish)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > policy->source_bytes || !litryn_source_projection_fits(length))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r = litryn_live_files_admit(policy, length, files, count, refused);
    if (r != LITRYN_OK)
    {
        return r;
    }
    void *memory = NULL;
    r = litryn_allocate(allocator, sizeof(litryn_editor_session), _Alignof(litryn_editor_session),
                        &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_editor_session *s = memory;
    *s = (litryn_editor_session){
        .allocator = allocator, .source_limit = policy->source_bytes, .edit_limit = policy->edits};
    litryn_vector_init(&s->languages_key, allocator, 1, 1);
    litryn_vector_init(&s->languages, allocator, 1, 1);
    r = litryn_editor_snapshot_open(s, bytes, length);
    if (r == LITRYN_OK)
    {
        s->eol = litryn_source_projection_get(s->projection).first_eol;
        r = litryn_source_history_create(allocator, 1000, 33554432, &s->history);
    }
    if (r == LITRYN_OK)
    {
        litryn_live_policy configured = *policy;
        configured.commit = (litryn_live_commit_participant){s, prepare, finish};
        configured.line_ending = s->eol == LITRYN_SOURCE_EOL_CRLF ? LITRYN_AUTHORED_EDIT_LINE_CRLF
                                 : s->eol == LITRYN_SOURCE_EOL_CR ? LITRYN_AUTHORED_EDIT_LINE_CR
                                                                  : LITRYN_AUTHORED_EDIT_LINE_LF;
        r = litryn_live_create_with_files(allocator, document, &configured, bytes, length, files,
                                          count, refused, &s->live);
        s->work = r == LITRYN_OK ? litryn_live_work(s->live) : NULL;
        if (r == LITRYN_OK)
        {
            litryn_live_source_adopt(s->live, s->text);
            r = litryn_live_frontend_prepare(s->live);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_editor_session_destroy(s);
        return r;
    }
    *out = s;
    return LITRYN_OK;
}

/* One written language tag, normalized as typography reads it, added to `tags` unless there;
 * of any length. */
static litryn_result language_found(void *user, size_t kind, const unsigned char *bytes,
                                    size_t length)
{
    (void)kind;
    litryn_vector *tags = user;
    const size_t at = tags->length;
    if (!length)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_append(tags, bytes, length);
    r = r == LITRYN_OK ? litryn_vector_append(tags, "", 1) : r;
    if (r != LITRYN_OK)
    {
        tags->length = at;
        return r;
    }
    unsigned char *tag = (unsigned char *)tags->data + at;
    /* Not a tag: the graph refuses it where it stands. */
    bool keep = !memchr(tag, 0, length) && litryn_presentation_language(tag, length);
    for (size_t known = 0; keep && known < at;)
    {
        const char *other = (const char *)tags->data + known;
        const size_t n = strlen(other);
        keep = n != length || memcmp(other, tag, length);
        known += n + 1;
    }
    if (!keep)
    {
        tags->length = at;
    }
    return LITRYN_OK;
}

/* Every literal `language:` the document writes, on a style, \\document, \\format, \\block or
 * element, and each project library's styles that set one. */
static litryn_result languages_read(const litryn_editor_session *s, litryn_vector *tags)
{
    static const litryn_document_literal_kind kinds[] = {
        {"language", LITRYN_PRESENTATION_LANGUAGE}};
    tags->length = 0;
    const litryn_result r = litryn_document_literals(
        s->allocator, litryn_live_authored(s->live), litryn_live_source(s->live),
        litryn_live_libraries(s->live), kinds, 1, language_found, tags);
    if (r != LITRYN_OK)
    {
        tags->length = 0;
    }
    return r;
}

/* What the declared languages are a function of, besides the project's files: every `language`
 * in the main file with what follows it to the end of the next line, where its value is written,
 * however long; ranges that overlap are taken once, so the key is never longer than the file. */
static litryn_result languages_key(const litryn_editor_session *s, litryn_vector *key)
{
    static const char word[] = "language";
    const size_t n = sizeof(word) - 1;
    litryn_result r = LITRYN_OK;
    size_t covered = 0;
    /* The newlines ending the line a `language` stands on and the next, kept while no newline
     * lies before the next one found: each byte is searched at most twice. */
    size_t first = 0;
    size_t second = 0;
    bool known = false;
    for (size_t at = 0; r == LITRYN_OK && at + n <= s->text->length; ++at)
    {
        const unsigned char *found = memchr(s->text->bytes + at, 'l', s->text->length - n + 1 - at);
        if (!found)
        {
            break;
        }
        at = (size_t)(found - s->text->bytes);
        if (memcmp(found, word, n))
        {
            continue;
        }
        const size_t start = at + n;
        if (!known || start > first)
        {
            const unsigned char *line =
                memchr(s->text->bytes + start, '\n', s->text->length - start);
            first = line ? (size_t)(line - s->text->bytes) : s->text->length;
            line = first < s->text->length
                       ? memchr(s->text->bytes + first + 1, '\n', s->text->length - first - 1)
                       : NULL;
            second = line ? (size_t)(line - s->text->bytes) : s->text->length;
            known = true;
        }
        const size_t end = second < s->text->length ? second + 1 : s->text->length;
        const size_t from = at > covered ? at : covered;
        if (end > from)
        {
            const size_t place[2] = {from, end - from};
            r = litryn_vector_append(key, place, sizeof(place));
            r = r == LITRYN_OK ? litryn_vector_append(key, s->text->bytes + from, end - from) : r;
            covered = end;
        }
        at += n - 1;
    }
    return r;
}

litryn_result litryn_editor_session_languages(litryn_editor_session *s, litryn_vector *tags)
{
    if (!s || !tags)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    tags->length = 0;
    litryn_vector key;
    litryn_result r = litryn_vector_init(&key, s->allocator, 1, 1);
    r = r == LITRYN_OK ? languages_key(s, &key) : r;
    const litryn_u64 files = litryn_library_bank_generation(litryn_live_libraries(s->live));
    const bool kept = r == LITRYN_OK && s->languages_known && s->languages_files == files &&
                      key.length == s->languages_key.length &&
                      (!key.length || !memcmp(key.data, s->languages_key.data, key.length));
    if (r == LITRYN_OK && !kept)
    {
        s->languages_known = false;
        r = languages_read(s, &s->languages);
        if (r == LITRYN_OK)
        {
            litryn_vector_destroy(&s->languages_key);
            s->languages_key = key;
            key = (litryn_vector){0};
            s->languages_files = files;
            s->languages_known = true;
        }
    }
    litryn_vector_destroy(&key);
    if (r == LITRYN_OK && s->languages.length)
    {
        r = litryn_vector_append(tags, s->languages.data, s->languages.length);
    }
    if (r != LITRYN_OK)
    {
        tags->length = 0;
    }
    return r;
}

size_t litryn_editor_session_resource_count(const litryn_editor_session *s)
{
    return s ? litryn_live_resource_count(s->live) : 0;
}

litryn_u64 litryn_editor_session_files_generation(const litryn_editor_session *s)
{
    return s ? litryn_library_bank_generation(litryn_live_libraries(s->live)) : 0;
}

litryn_result litryn_editor_session_library_supply(litryn_editor_session *s, const char *path,
                                                   const void *bytes, size_t length)
{
    return s ? litryn_live_library_supply(s->live, path, bytes, length)
             : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_book_context(litryn_editor_session *s, const char *book,
                                                 const char *own)
{
    return s ? litryn_live_book_context(s->live, book, own) : LITRYN_ERROR_INVALID_ARGUMENT;
}

void litryn_editor_session_destroy(litryn_editor_session *s)
{
    if (!s)
    {
        return;
    }
    checkpoint_clear(&s->pending_export);
    checkpoint_clear(&s->saved);
    checkpoint_clear(&s->exported);
    litryn_live_destroy(s->live);
    litryn_vector_destroy(&s->languages_key);
    litryn_vector_destroy(&s->languages);
    litryn_language_scope_destroy(&s->names);
    litryn_vector_destroy(&s->licensed);
    litryn_source_history_destroy(s->history);
    litryn_editor_snapshot_drop(s->projection, s->text);
    for (size_t i = 0; i < s->ack_count; ++i)
    {
        litryn_vector_destroy(&s->acknowledgements[i].signature);
    }
    litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_editor_session));
}

/* A command's text whole as a NUL-ended name, appended to *name, which the caller initialized. */
litryn_result litryn_editor_session_text_name(litryn_spelling *name, const litryn_editor_command *c)
{
    return c->length && memchr(c->text, 0, c->length)
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : litryn_spelling_append(name, c->text, c->length);
}

/* Room for an edit's bytes in *room, which the caller initialized: `fixed` bytes beside the
 * `names` bytes of the names it spells, however long (DEVELOPMENT "No artificial limits"). */
litryn_result litryn_editor_session_edit_room(litryn_spelling *room, size_t names, size_t fixed,
                                              char **bytes, size_t *capacity)
{
    if (names > SIZE_MAX / 4 - fixed)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *capacity = names + fixed;
    return litryn_spelling_extend(room, *capacity, bytes);
}

/* The problem a refused fill names when it names no paint (field 0, a box's or a paragraph's
 * fill), or zero. */
unsigned litryn_editor_session_fill_problem(const litryn_publishing *p, bool fill,
                                            const char *value)
{
    return fill && p && !litryn_publishing_paint_named(p, value)
               ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAINT_NAME
               : 0;
}

/* Applies the step Undo or Redo replays: this file's batch, and a book step's other files' with
 * it, each only while its bytes are those the step left (after it for Undo, before for Redo). */
static litryn_result replay_step(litryn_editor_session *s, litryn_u64 epoch, litryn_u64 revision,
                                 bool redo, const litryn_source_edit *edits, size_t count,
                                 litryn_live_update *out)
{
    const book_step *step = litryn_source_history_replay_attachment(s->history, redo);
    if (!step)
    {
        return litryn_live_apply(s->live, epoch, revision, edits, count, out);
    }
    litryn_live_file_edit *files = NULL;
    litryn_result r = litryn_allocate(s->allocator, step->count * sizeof(*files),
                                      _Alignof(litryn_live_file_edit), (void **)&files);
    for (size_t i = 0; r == LITRYN_OK && i < step->count; ++i)
    {
        const book_part *part = step->parts + i;
        files[i] = (litryn_live_file_edit){.path = part->path,
                                           .digest = redo ? part->before : part->after};
        litryn_source_history_entry_batch(part->edits, redo, &files[i].edits, &files[i].count);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_book(s->live, epoch, revision, edits, count, files, step->count, true,
                                   out);
        /* A file supplied anew since the step: nothing is restored. */
        r = r == LITRYN_ERROR_REVISION_MISMATCH && revision == litryn_live_get(s->live).revision
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
    }
    litryn_deallocate(s->allocator, files, step->count * sizeof(*files),
                      _Alignof(litryn_live_file_edit));
    return r;
}

/* Commits the session's own edits with those of its book's other files (`others`, grouped by file,
 * each one's source entry parallel in `entries`): one book transaction, one Undo step
 * (LANGUAGE "Books: included files"). With no other file's edit, the own edits alone, as a
 * planner's (`planned`) or structural. A transaction with no own edit is refused: another file's
 * record is edited in its own session. */
litryn_result litryn_editor_session_apply_with_files(litryn_editor_session *s, litryn_u64 revision,
                                                     const litryn_source_edit *own,
                                                     size_t own_count,
                                                     const litryn_source_edit *others,
                                                     const litryn_u32 *entries, size_t count,
                                                     bool planned, litryn_live_update *out)
{
    const litryn_u64 epoch = litryn_live_get(s->live).epoch;
    if (!count)
    {
        return planned
                   ? litryn_live_apply_planned(s->live, epoch, revision, own, own_count, out)
                   : litryn_live_apply_structural(s->live, epoch, revision, own, own_count, out);
    }
    const litryn_library_book *book = litryn_live_book(s->live);
    /* Each file the edits change, however many the book holds: its edits and digest. */
    size_t files = 0;
    for (size_t at = 0; at < count; ++at)
    {
        files += !at || entries[at] != entries[at - 1];
    }

    typedef struct
    {
        litryn_live_file_edit edit;
        unsigned char digest[32];
    } changed_file;

    if (files > SIZE_MAX / sizeof(changed_file) || files > SIZE_MAX / sizeof(litryn_live_file_edit))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    changed_file *held = NULL;
    litryn_live_file_edit *changed = NULL;
    litryn_result r = litryn_allocate(s->allocator, files * sizeof(*held), _Alignof(changed_file),
                                      (void **)&held);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, files * sizeof(*changed), _Alignof(litryn_live_file_edit),
                            (void **)&changed);
    }
    size_t changed_count = 0;
    for (size_t at = 0; r == LITRYN_OK && at < count;)
    {
        const litryn_u32 file = entries[at];
        size_t end = at;
        while (end < count && entries[end] == file)
        {
            ++end;
        }
        /* A library's artwork is edited in the library's own session (EDITOR_APP "Library
         * sessions"), never from a document using it. */
        if (!own_count || !book || !file || file > book->count || book->files[file - 1].used)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        changed_file *f = held + changed_count;
        memcpy(f->digest, litryn_library_module_view(book->files[file - 1].module).digest,
               sizeof(f->digest));
        changed[changed_count++] = (litryn_live_file_edit){.path = book->files[file - 1].path,
                                                           .digest = f->digest,
                                                           .edits = others + at,
                                                           .count = end - at};
        at = end;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_book(s->live, epoch, revision, own, own_count, changed, changed_count,
                                   false, out);
    }
    if (changed)
    {
        litryn_deallocate(s->allocator, changed, files * sizeof(*changed),
                          _Alignof(litryn_live_file_edit));
    }
    if (held)
    {
        litryn_deallocate(s->allocator, held, files * sizeof(*held), _Alignof(changed_file));
    }
    return r;
}

static bool session_authorized(const litryn_editor_session *s);

static litryn_result source_edit(litryn_editor_session *s, const litryn_editor_command *c,
                                 litryn_live_update *out)
{
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&edits, c->count);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->count; ++i)
    {
        const litryn_editor_source_change *change = c->changes + i;
        size_t from = 0;
        size_t to = 0;
        unsigned char *insert = NULL;
        size_t inserted = 0;
        r = litryn_source_projection_to_byte(s->projection, c->revision, change->from, &from);
        if (r == LITRYN_OK)
        {
            r = litryn_source_projection_to_byte(s->projection, c->revision, change->to, &to);
        }
        if (r == LITRYN_OK && from > to)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_source_projection_insert(s->allocator, change->text, change->length, s->eol,
                                                s->source_limit, &insert, &inserted);
        }
        if (r == LITRYN_OK)
        {
            const litryn_source_edit edit = {from, to - from, insert, inserted};
            r = litryn_vector_append(&edits, &edit, 1);
        }
        if (r != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, insert, inserted, 1);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply(s->live, litryn_live_get(s->live).epoch, c->revision, edits.data,
                              edits.length, out);
    }
    litryn_source_edit *owned = edits.data;
    for (size_t i = 0; i < edits.length; ++i)
    {
        litryn_deallocate(s->allocator, (void *)owned[i].insert, owned[i].insert_length, 1);
    }
    litryn_vector_destroy(&edits);
    return r;
}

litryn_result litryn_editor_session_extract(litryn_editor_session *s,
                                            litryn_live_edit_target target, void *destination,
                                            size_t capacity, size_t *length)
{
    return s ? litryn_live_extract(s->live, target, destination, capacity, length)
             : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_copy_source(litryn_editor_session *s,
                                                litryn_live_edit_target target, litryn_vector *out)
{
    return s ? litryn_live_copy_source(s->live, target, out) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_reveal(litryn_editor_session *s, const litryn_editor_command *c,
                                           litryn_editor_receipt *out)
{
    if (!s || !c || !out || c->sequence || c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_live_format_selection selected = {.visual = c->format_visual, .target = c->target};
    litryn_result r = LITRYN_OK;
    if (!selected.visual)
    {
        size_t from;
        size_t to;
        r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &from);
        if (r == LITRYN_OK)
        {
            r = litryn_source_projection_to_byte(s->projection, c->revision, c->to, &to);
        }
        if (r != LITRYN_OK || from > to)
        {
            return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        }
        selected.target.epoch = litryn_live_get(s->live).epoch;
        selected.target.revision = c->revision;
        selected.source = (litryn_authored_edit_selection){
            from, to - from, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            to == from ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    }
    litryn_authored_edit_selection source;
    litryn_editor_receipt result = {0};
    size_t pending = SIZE_MAX;
    r = c->reveal_component
            ? litryn_live_reveal_component(s->live, c->target, &source)
            : litryn_live_reveal_at(s->live, selected, &source, &result.reveal, &pending);
    /* The source widget supplies a position, not a native affinity. Prefer
     * BEFORE_NEXT; at a Text end only AFTER_PREVIOUS may have an exact stop.
     * Each query still requires one unique current source/affinity placement. */
    if (r == LITRYN_ERROR_INVALID_ARGUMENT && !c->format_visual && !c->reveal_component &&
        c->from == c->to && pending == SIZE_MAX)
    {
        selected.source.start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        selected.source.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        r = litryn_live_reveal_at(s->live, selected, &source, &result.reveal, &pending);
    }
    if (r != LITRYN_OK && pending != SIZE_MAX)
    {
        out->reveal_page = pending + 1;
        return r;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_utf16(s->projection, c->revision, source.start,
                                              &result.selection_from);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_utf16(s->projection, c->revision,
                                              source.start + source.length, &result.selection_to);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    result.has_selection = true;
    *out = result;
    return LITRYN_OK;
}

void litryn_editor_session_document_release(document_settings *d)
{
    litryn_publishing_report_destroy(&d->graph);
    d->graph.result = NULL;
}

litryn_result litryn_editor_session_document_acquire(litryn_editor_session *s, litryn_u64 revision,
                                                     document_settings *d)
{
    *d = (document_settings){0};
    litryn_result r = litryn_live_frontend_prepare(s->live);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The graph first: asking for it may compose the book afresh, so the result read after it
     * is the one every handle below belongs to. */
    r = litryn_editor_session_publishing(s, revision, &d->graph);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    /* In an included file's session the document's settings are its book's main file's. */
    if (r == LITRYN_OK && litryn_authored_result_main_entry(authored) != 0)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        litryn_publishing_report_destroy(&d->graph);
        *d = (document_settings){0};
        return r;
    }
    d->id = entry.id;
    litryn_flow_budget budget = {.max_visits = SIZE_MAX,
                                 .max_bytes = SIZE_MAX,
                                 .max_records = SIZE_MAX,
                                 .max_logical = SIZE_MAX,
                                 .max_depth = 64,
                                 .max_persistent_empty = SIZE_MAX};
    r = litryn_document_config_collect(litryn_live_source(s->live), entry.id, authored, &budget,
                                       &d->config);
    if (r == LITRYN_OK && d->graph.outcome == LITRYN_PUBLISHING_READY)
    {
        r = litryn_publishing_get(d->graph.result, &d->view);
        if (r == LITRYN_OK && d->view.document_style != SIZE_MAX)
        {
            d->style = &d->view.styles[d->view.document_style];
        }
        if (r == LITRYN_OK)
        {
            r = litryn_composition_resolve_scope(
                s->allocator, litryn_live_source(s->live), entry.id, authored, &budget,
                d->graph.result, SIZE_MAX, NULL, litryn_authored_handle_null(), &d->resolution);
        }
    }
    else if (r == LITRYN_OK)
    {
        /* Without a graph only a document naming no style resolves (to the defaults). */
        r = litryn_composition_resolve(s->allocator, litryn_live_source(s->live), entry.id,
                                       authored, &budget, &d->resolution);
    }
    if (r != LITRYN_OK)
    {
        litryn_editor_session_document_release(d);
    }
    return r;
}

litryn_result litryn_editor_session_language_acquire(litryn_editor_session *s,
                                                     const document_settings *d,
                                                     litryn_document_language *out)
{
    litryn_flow_budget budget = {.max_visits = SIZE_MAX, .max_bytes = SIZE_MAX};
    return litryn_document_language_resolve(
        s->allocator, litryn_live_source(s->live), d->id, litryn_live_authored(s->live), &d->config,
        d->graph.outcome == LITRYN_PUBLISHING_READY ? d->graph.result : NULL, &budget, out);
}

/* The document's style is its `\\document` call, written without options: it takes them as a new
 * list rather than through the planners, which read one. */
bool litryn_editor_session_document_bare(const document_settings *d)
{
    return d->style && !strcmp(d->style->id, LITRYN_PUBLISHING_DOCUMENT_STYLE) &&
           !d->style->whole.length;
}

/* The edits that give the document's style the flat `options` (source text such as
 * `language: "da"` or `align: justify, hyphenate: true`), in one transaction: written into the
 * `\\document` call, which is the document's style (LANGUAGE §6), or a new `\\document(…)` at the
 * top of the source. Another file's `\\document` is that file's to edit, so it refuses. */
litryn_result litryn_editor_session_document_options(litryn_editor_session *s,
                                                     const document_settings *d,
                                                     litryn_u64 revision, const char *options,
                                                     char *bytes, size_t capacity,
                                                     litryn_source_edit *edits, size_t *count)
{
    *count = 0;
    if (d->graph.outcome != LITRYN_PUBLISHING_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *eol = s->eol == LITRYN_SOURCE_EOL_CRLF ? "\r\n"
                      : s->eol == LITRYN_SOURCE_EOL_CR ? "\r"
                                                       : "\n";
    if (!d->style)
    {
        const size_t start =
            s->text->length >= 3 && !memcmp(s->text->bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
        const int n = snprintf(bytes, capacity, "\\document(%s)%s%s", options, eol, eol);
        if (n < 0 || (size_t)n >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        edits[0] = (litryn_source_edit){start, 0, bytes, (size_t)n};
        *count = 1;
        return LITRYN_OK;
    }
    if (d->style->library || d->style->whole.source_entry) /* Or another file's. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin whole = d->style->whole;
    if (litryn_editor_session_document_bare(d))
    {
        /* A `\\document` without options takes them as its list, after its name. */
        const int n = snprintf(bytes, capacity, "(%s)", options);
        if (n < 0 || (size_t)n >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        edits[0] = (litryn_source_edit){whole.start, 0, bytes, (size_t)n};
        *count = 1;
        return LITRYN_OK;
    }
    /* Several options written as one: the planner places them as it places one. */
    const litryn_authored_origin none = {0};
    const char *colon = strchr(options, ':');
    char name[64];
    if (!colon || (size_t)(colon - options) >= sizeof(name))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(name, options, (size_t)(colon - options));
    name[colon - options] = 0;
    const char *spelling = colon + 1;
    while (*spelling == ' ')
    {
        ++spelling;
    }
    const size_t no_comma = SIZE_MAX;
    litryn_publishing_style_plan plan;
    const litryn_result r = litryn_publishing_record_plan(
        litryn_live_source(s->live), revision, whole, whole, &none, &none, &no_comma, 1, 0, 0,
        false, false, NULL, name, spelling, bytes, capacity, &plan);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memcpy(edits, plan.edits, plan.count * sizeof(*edits));
    *count = plan.count;
    return LITRYN_OK;
}

/* Commands a book admits (LANGUAGE §7): each kind's planners were audited to plan only the
 * session's own file's bytes, each refusing a target of another file itself, and each is shown
 * so by a test of both outcomes (test_includes.c); Label rename changes other files with the
 * session's own as one book transaction (book_step). Others refuse in a book until audited. */
static bool book_admits(litryn_editor_command_kind kind)
{
    switch (kind)
    {
        case LITRYN_EDITOR_SOURCE_EDIT:
        case LITRYN_EDITOR_UNDO:
        case LITRYN_EDITOR_REDO:
        case LITRYN_EDITOR_EXPORT_SNAPSHOT:
        case LITRYN_EDITOR_MARK_SNAPSHOT:
        case LITRYN_EDITOR_REPLACE_DOCUMENT:
        case LITRYN_EDITOR_TRUST:
        case LITRYN_EDITOR_VISUAL_EDIT:
        case LITRYN_EDITOR_SET_FORMAT:
        case LITRYN_EDITOR_TEXT_STYLE:
        case LITRYN_EDITOR_PARAGRAPH_STYLE:
        case LITRYN_EDITOR_PARAGRAPH_KIND:
        case LITRYN_EDITOR_PARAGRAPH_LEAVE:
        case LITRYN_EDITOR_PARAGRAPH_COMPOSITION:
        case LITRYN_EDITOR_PARAGRAPH_FIELDS: /* In this file's text, or a style declared in it. */
        case LITRYN_EDITOR_PARAGRAPH_LEVEL:
        case LITRYN_EDITOR_ELEMENT_STYLE:
        case LITRYN_EDITOR_TABLE_EDIT:
        case LITRYN_EDITOR_LINK_EDIT:
        case LITRYN_EDITOR_INSERT:
        case LITRYN_EDITOR_REFERENCE:
        case LITRYN_EDITOR_DOCUMENT_IDENTITY:
        case LITRYN_EDITOR_NON_PRINTING:
        case LITRYN_EDITOR_SET_LANGUAGE:
        case LITRYN_EDITOR_SET_COMPOSITION:
        case LITRYN_EDITOR_COMPOSITION_RECORD:
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_CREATE:
        case LITRYN_EDITOR_STYLE_DUPLICATE:
        case LITRYN_EDITOR_STORY_COMPOSITION:
        case LITRYN_EDITOR_STORY_STYLE:
        case LITRYN_EDITOR_PAGE_NUMBERING:
        case LITRYN_EDITOR_MARGIN_TEXT:
        case LITRYN_EDITOR_COUNTER_STYLE:
        case LITRYN_EDITOR_FRAME_GEOMETRY:
        case LITRYN_EDITOR_FRAME_PROPERTIES:
        case LITRYN_EDITOR_GRAPHIC_PAINT:
        case LITRYN_EDITOR_GRAPHIC_LINE:
        case LITRYN_EDITOR_BOX_EDIT:
        case LITRYN_EDITOR_DECORATION_FIELD:
        case LITRYN_EDITOR_USE_INPUT:
        case LITRYN_EDITOR_VALUE_SET:
        case LITRYN_EDITOR_FRAME_THREAD:
        case LITRYN_EDITOR_FLOW_SET:
        case LITRYN_EDITOR_OWNER_DECORATIONS:
        case LITRYN_EDITOR_FIGURE_SET:
        case LITRYN_EDITOR_GRAPHIC:
        case LITRYN_EDITOR_FRAME_CREATE:
        case LITRYN_EDITOR_VALUE_FIX:
        case LITRYN_EDITOR_FONT_ADD:
        case LITRYN_EDITOR_LABEL_RENAME:
        case LITRYN_EDITOR_PAGE_CREATE: /* After this file's last declaration; any file's paper. */
        case LITRYN_EDITOR_PAGE_ORDER:  /* This file's units among their own places. */
        case LITRYN_EDITOR_FRAME_FIT:   /* Measured in the book; its route and page this file's. */
        case LITRYN_EDITOR_PAGE_TREE:   /* This file's nodes; tree_book_guard refuses the rest. */
        case LITRYN_EDITOR_IMAGE:       /* This file's image, or a new one on its own page. */
            return true;
        default:
            return false;
    }
}

/* A name's length, 0 for NULL (it names nothing then). */
static size_t name_length(const char *name)
{
    return name ? strlen(name) : 0;
}

/* The records a command may name, by the table its planner looks the name up in. */
enum
{
    BOOK_STYLES = 1u,
    BOOK_STORIES = 2u,
    BOOK_FRAMES = 4u,
    BOOK_NODES = 8u, /* A tree node: by id, or #N for the Nth. */
    BOOK_OWNERS = 16u,
    BOOK_PAGES = 32u,
    BOOK_SEQUENCES = 64u,
    BOOK_VALUES = 128u,
};

/* Whether a record that a name finds in one of these tables stands in another file. Ids are one
 * namespace across a book's files and declarations another, so a name finds one record a table. */
static bool named_elsewhere(const litryn_publishing_view *v, unsigned tables, const char *name,
                            size_t length)
{
    bool elsewhere = false;
    for (size_t i = 0; (tables & BOOK_STYLES) && i < v->style_count; ++i)
    {
        elsewhere |= v->styles[i].whole.source_entry && named(v->styles[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_STORIES) && i < v->single_story_count; ++i)
    {
        elsewhere |= v->stories[i].text.source_entry && named(v->stories[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_FRAMES) && i < v->source_frame_count; ++i)
    {
        elsewhere |= litryn_publishing_frame_at(v->order, i).definition->own_origin.source_entry &&
                     named(litryn_publishing_frame_at(v->order, i).id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_OWNERS) && i < v->owner_count; ++i)
    {
        elsewhere |= v->owners[i].whole.source_entry && named(v->owners[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_PAGES) && i < v->page_count; ++i)
    {
        elsewhere |= litryn_publishing_page_origin(
                         litryn_publishing_page_definition_at(v->order, i), v->sequences)
                         .source_entry &&
                     named(litryn_publishing_page_at(v->order, i).id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_SEQUENCES) && i < v->sequence_count; ++i)
    {
        elsewhere |= v->sequences[i].whole.source_entry && named(v->sequences[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_VALUES) && i < v->value_count; ++i)
    {
        elsewhere |= v->values[i].whole.source_entry && named(v->values[i].id, name, length);
    }
    if ((tables & BOOK_NODES) && length > 1 && name[0] == '#')
    {
        size_t at = 0;
        bool digits = true;
        for (size_t k = 1; k < length && digits; ++k)
        {
            digits = name[k] >= '0' && name[k] <= '9' && at <= v->node_count;
            at = at * 10 + (size_t)(name[k] - '0');
        }
        elsewhere |= digits && at < v->node_count && v->nodes[at].whole.source_entry;
    }
    for (size_t i = 0; (tables & BOOK_NODES) && i < v->node_count; ++i)
    {
        elsewhere |= v->nodes[i].whole.source_entry && named(v->nodes[i].id, name, length);
    }
    return elsewhere;
}

/* Whether an admitted command's target is in another file of the book: the planner refuses it
 * anyway; this names why (tree refusal `included`). The target is found as its planner finds
 * it: the document (its `\document` and the document style), a style by declaration name, a
 * counter's `for:` style by its command and level, an element by id, a graphic by id or #N. A
 * visual target needs no lookup, another file's text having none in a book (native_presentation),
 * but for the style its paragraph's own fields go into. */
static bool book_target_elsewhere(litryn_editor_session *s, const litryn_editor_command *c)
{
    const char *text = c->text ? c->text : "";
    const size_t text_length = c->text ? c->length : 0;
    const char *key = c->style;
    size_t key_length = strlen(key);
    unsigned by_key = 0;
    unsigned by_text = 0;
    bool document = false;
    switch (c->kind)
    {
        case LITRYN_EDITOR_DOCUMENT_IDENTITY:
        case LITRYN_EDITOR_NON_PRINTING:
        case LITRYN_EDITOR_SET_LANGUAGE:
        case LITRYN_EDITOR_SET_COMPOSITION:
        case LITRYN_EDITOR_COMPOSITION_RECORD:
            document = true;
            break;
        case LITRYN_EDITOR_COUNTER_STYLE:
        case LITRYN_EDITOR_FIGURE_SET:
        case LITRYN_EDITOR_GRAPHIC:
        case LITRYN_EDITOR_IMAGE:
        case LITRYN_EDITOR_FRAME_CREATE:
        case LITRYN_EDITOR_VALUE_FIX:
        case LITRYN_EDITOR_LABEL_RENAME:
        case LITRYN_EDITOR_PAGE_CREATE:
        case LITRYN_EDITOR_FRAME_FIT:
            break; /* Looked up below. */
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_CREATE:
        case LITRYN_EDITOR_STYLE_DUPLICATE:
            by_key = BOOK_STYLES;
            break;
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
            by_text = BOOK_STYLES;
            break;
        case LITRYN_EDITOR_STORY_COMPOSITION:
        case LITRYN_EDITOR_STORY_STYLE:
        case LITRYN_EDITOR_FRAME_THREAD:
            by_text = BOOK_STORIES;
            break;
        case LITRYN_EDITOR_FRAME_GEOMETRY:
        case LITRYN_EDITOR_FRAME_PROPERTIES:
            by_text = BOOK_FRAMES;
            break;
        case LITRYN_EDITOR_GRAPHIC_PAINT:
        case LITRYN_EDITOR_GRAPHIC_LINE:
        case LITRYN_EDITOR_USE_INPUT:
            by_key = BOOK_NODES;
            break;
        case LITRYN_EDITOR_BOX_EDIT:
            by_key = BOOK_STYLES | BOOK_FRAMES | BOOK_NODES;
            break;
        case LITRYN_EDITOR_DECORATION_FIELD:
            by_key = BOOK_OWNERS;
            by_text = BOOK_FRAMES;
            break;
        case LITRYN_EDITOR_PAGE_NUMBERING:
        case LITRYN_EDITOR_MARGIN_TEXT:
            by_key = BOOK_PAGES | BOOK_SEQUENCES;
            break;
        case LITRYN_EDITOR_FLOW_SET:
            by_text = BOOK_SEQUENCES;
            break;
        case LITRYN_EDITOR_OWNER_DECORATIONS:
            by_text = BOOK_PAGES | BOOK_SEQUENCES;
            break;
        case LITRYN_EDITOR_VALUE_SET:
            by_key = BOOK_VALUES;
            break;
        case LITRYN_EDITOR_PARAGRAPH_FIELDS:
        {
            litryn_live_paragraph_chain chain;
            if (c->furniture_field != LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE ||
                litryn_live_paragraph_suppliers(s->live, c->target, &chain) != LITRYN_OK)
            {
                return false;
            }
            key = chain.named;
            key_length = strlen(key);
            by_key = BOOK_STYLES;
            break;
        }
        default:
            return false; /* No named target: Source edits, history, visual targets (authority). */
    }
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    if (litryn_editor_session_publishing(s, c->revision, &graph) != LITRYN_OK ||
        graph.outcome != LITRYN_PUBLISHING_READY ||
        litryn_publishing_get(graph.result, &v) != LITRYN_OK)
    {
        litryn_publishing_report_destroy(&graph);
        return false;
    }
    bool elsewhere = named_elsewhere(&v, by_key, key, key_length) ||
                     named_elsewhere(&v, by_text, text, text_length);
    if (document)
    {
        /* The \document is the main file's; the document style may be any file's. */
        elsewhere |= litryn_authored_result_main_entry(litryn_live_authored(s->live)) != 0;
        elsewhere |= c->kind != LITRYN_EDITOR_DOCUMENT_IDENTITY &&
                     c->kind != LITRYN_EDITOR_NON_PRINTING && v.document_style < v.style_count &&
                     v.styles[v.document_style].whole.source_entry;
    }
    if (c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        /* The style litryn_publishing_counter_style writes into. */
        const litryn_publishing_style *t = litryn_publishing_counter_style_chosen(
            graph.result, c->furniture_field, (unsigned)c->frame_columns, c->style);
        elsewhere = t && t->whole.source_entry;
    }
    /* A new page copies its reference page's decorations, header and footer as written: another
     * file's refuse. */
    for (size_t i = 0; c->kind == LITRYN_EDITOR_PAGE_CREATE && i < v.page_count; ++i)
    {
        elsewhere |=
            named(litryn_publishing_page_at(v.order, i).id, text, text_length) &&
            (litryn_publishing_page_definition_at(v.order, i)->decorations_origin.source_entry ||
             litryn_publishing_page_definition_at(v.order, i)
                 ->margin_text_origins[0]
                 .source_entry ||
             litryn_publishing_page_definition_at(v.order, i)->margin_text_origins[1].source_entry);
    }
    /* A label by its declaration: its references in any file follow it (a book transaction). */
    if (c->kind == LITRYN_EDITOR_LABEL_RENAME && key_length)
    {
        const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
        const litryn_semantic_entry *label = litryn_semantic_find_label(x, key);
        elsewhere = label && litryn_semantic_origin(x, label).source_entry;
    }
    /* An image by #N (none when new), and the page it is placed on. */
    if (c->kind == LITRYN_EDITOR_IMAGE && c->image)
    {
        const litryn_publishing_image *g = c->image;
        elsewhere |= named_elsewhere(&v, BOOK_NODES, g->id, strlen(g->id)) ||
                     (c->image_operation <= LITRYN_PUBLISHING_IMAGE_UPDATE &&
                      named_elsewhere(&v, BOOK_PAGES, g->page_id, strlen(g->page_id)));
    }
    /* A graphic by #N, and the page it is placed on. */
    if (c->kind == LITRYN_EDITOR_GRAPHIC && c->graphic)
    {
        const litryn_publishing_graphic *g = c->graphic;
        elsewhere |= named_elsewhere(&v, BOOK_NODES, g->id, strlen(g->id)) ||
                     named_elsewhere(&v, BOOK_PAGES, g->page_id, strlen(g->page_id));
    }
    /* A new frame's page, the story it threads into and the frame it follows. */
    if (c->kind == LITRYN_EDITOR_FRAME_CREATE && c->frame_create)
    {
        const litryn_publishing_frame_create *f = c->frame_create;
        elsewhere |= named_elsewhere(&v, BOOK_PAGES, f->page, name_length(f->page)) ||
                     named_elsewhere(&v, BOOK_STORIES, f->story, name_length(f->story)) ||
                     named_elsewhere(&v, BOOK_FRAMES, f->after, name_length(f->after));
    }
    /* A field fixed by its start: another file's field there, and none of the session's own. */
    for (size_t f = 0; c->kind == LITRYN_EDITOR_VALUE_FIX && f + 8 <= text_length; f += 8)
    {
        litryn_u64 start = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            start = start << 8 | ((const unsigned char *)text)[f + i];
        }
        bool own = false, other = false;
        for (size_t i = 0; i < v.value_binding_count; ++i)
        {
            if (v.value_bindings[i].origin.start == start)
            {
                own |= !v.value_bindings[i].origin.source_entry;
                other |= v.value_bindings[i].origin.source_entry != 0;
            }
        }
        elsewhere |= other && !own;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_FIT)
    {
        /* Fit writes the height of the route's last frame; Extend copies that frame's page after
         * it and lists new frames in its story's `through:` (litryn_frame_fit_measure). */
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        const size_t at = litryn_spelling_append(&id, text, text_length) == LITRYN_OK
                              ? litryn_publishing_thread_tail(&v, id.bytes)
                              : SIZE_MAX;
        litryn_spelling_destroy(&id);
        const litryn_publishing_frame_view tail_position = litryn_publishing_frame_at(v.order, at);
        const litryn_publishing_frame *tail = tail_position.definition;
        const bool extend = c->composition_value == LITRYN_FRAME_FIT_EXTEND;
        elsewhere =
            tail && (litryn_publishing_frame_origin(tail, v.sequences).source_entry ||
                     (extend && (tail->listed.source_entry ||
                                 (tail->story < v.single_story_count &&
                                  v.stories[tail->story].through.source_entry) ||
                                 (tail_position.page < v.page_count &&
                                  litryn_publishing_page_definition_at(v.order, tail_position.page)
                                      ->declaration.source_entry))));
    }
    if (c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        /* The figure by ordinal, as litryn_editor_session_figure_set_command finds it. */
        const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
        const litryn_semantic_entry *figure = litryn_editor_figure_at(x, c->frame_columns);
        elsewhere = figure && litryn_semantic_origin(x, figure).source_entry;
    }
    litryn_publishing_report_destroy(&graph);
    return elsewhere;
}

/* Whether a command would plan from a graph holding needs-trust stand-ins (LANGUAGE §9): an
 * option Lua computes stands in as one of its kind until trust, and a planner reading the graph
 * could write that stand-in into source. Such commands wait for trust, as before stand-ins; Source,
 * page text, tables, history and trust itself do not read the graph. */
static bool plans_from_stand_ins(litryn_editor_session *s, const litryn_editor_command *c)
{
    switch (c->kind)
    {
        case LITRYN_EDITOR_SOURCE_EDIT:
        case LITRYN_EDITOR_VISUAL_EDIT:
        case LITRYN_EDITOR_UNDO:
        case LITRYN_EDITOR_REDO:
        case LITRYN_EDITOR_TRUST:
        case LITRYN_EDITOR_EXPORT_SNAPSHOT:
        case LITRYN_EDITOR_MARK_SNAPSHOT:
        case LITRYN_EDITOR_REPLACE_DOCUMENT:
        case LITRYN_EDITOR_PARAGRAPH_LEAVE:
        case LITRYN_EDITOR_PARAGRAPH_LEVEL:
        case LITRYN_EDITOR_ELEMENT_STYLE:
        case LITRYN_EDITOR_TABLE_EDIT:
        case LITRYN_EDITOR_LINK_EDIT:
        case LITRYN_EDITOR_INSERT:
        case LITRYN_EDITOR_REFERENCE:
            return false;
        default:
            break;
    }
    if (session_authorized(s))
    {
        return false;
    }
    litryn_publishing_report graph = {0};
    litryn_publishing_view v;
    bool standing = false;
    if (litryn_editor_session_publishing(s, c->revision, &graph) == LITRYN_OK &&
        graph.outcome == LITRYN_PUBLISHING_READY &&
        litryn_publishing_get(graph.result, &v) == LITRYN_OK)
    {
        for (size_t i = 0; i < v.warning_count && !standing; ++i)
        {
            standing = v.warnings[i].kind == LITRYN_PUBLISHING_WARNING_NEEDS_TRUST;
        }
    }
    litryn_publishing_report_destroy(&graph);
    return standing;
}

/* Whether a step of command kind `command` changes an object, on a page or written in text, as the
 * canvas, Layers and Properties do: Undo and Redo of it select that object (EDITOR_APP "Undo and
 * Redo of an object"). */
static bool object_step(unsigned command)
{
    switch (command)
    {
        case LITRYN_EDITOR_FRAME_GEOMETRY:
        case LITRYN_EDITOR_FRAME_CREATE:
        case LITRYN_EDITOR_FRAME_PROPERTIES:
        case LITRYN_EDITOR_FRAME_FIT:
        case LITRYN_EDITOR_GRAPHIC:
        case LITRYN_EDITOR_GRAPHIC_PAINT:
        case LITRYN_EDITOR_GRAPHIC_LINE:
        case LITRYN_EDITOR_IMAGE:
        case LITRYN_EDITOR_BOX_EDIT:
        case LITRYN_EDITOR_PAGE_TREE:
        case LITRYN_EDITOR_USE_PLACE:
        case LITRYN_EDITOR_USE_INPUT:
        case LITRYN_EDITOR_FIGURE_SET:
        case LITRYN_EDITOR_FREE_MOVE:
        case LITRYN_EDITOR_TEXT_OBJECT_SET:
        case LITRYN_EDITOR_TEXT_OBJECT_MOVE:
        case LITRYN_EDITOR_TEXT_OBJECT_DELETE:
            return true;
        default:
            return false;
    }
}

litryn_result litryn_editor_session_selected(const litryn_editor_session *s,
                                             const litryn_editor_command *c,
                                             litryn_live_format_selection *out)
{
    *out = (litryn_live_format_selection){.visual = c->format_visual, .target = c->target};
    if (c->format_visual)
    {
        return LITRYN_OK;
    }
    size_t from = 0;
    size_t to = 0;
    out->target.epoch = litryn_live_get(s->live).epoch;
    out->target.revision = c->revision;
    litryn_result r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &from);
    r = r == LITRYN_OK ? litryn_source_projection_to_byte(s->projection, c->revision, c->to, &to)
                       : r;
    if (r == LITRYN_OK && from > to)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->source = (litryn_authored_edit_selection){from, to >= from ? to - from : 0,
                                                   LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                   LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    return r;
}

bool litryn_editor_session_named_range(const litryn_editor_session *s, litryn_u64 revision,
                                       size_t start, size_t length, litryn_editor_receipt *receipt)
{
    size_t from;
    size_t to;
    if (litryn_source_projection_to_utf16(s->projection, revision, start, &from) != LITRYN_OK ||
        litryn_source_projection_to_utf16(s->projection, revision, start + length, &to) !=
            LITRYN_OK)
    {
        return false;
    }
    receipt->has_selection = true;
    receipt->selection_from = from;
    receipt->selection_to = to;
    return true;
}

void litryn_editor_session_named_refusal(const litryn_editor_session *s,
                                         litryn_editor_receipt *receipt)
{
    size_t start = 0;
    size_t length = 0;
    const litryn_live_edit_refusal refusal = litryn_live_edit_refused(s->live, &start, &length);
    if (refusal != LITRYN_LIVE_EDIT_REFUSAL_NONE &&
        litryn_editor_session_named_range(s, litryn_live_get(s->live).revision, start, length,
                                          receipt))
    {
        receipt->edit_refusal = (unsigned)refusal;
    }
}

/* A selection as a step's place and back: the kinds and sides of both ends in its tag. */
static litryn_source_history_place selection_place(const litryn_authored_edit_post_selection *p)
{
    return (litryn_source_history_place){
        p->start, p->length,
        (unsigned)p->kind | (unsigned)p->start_affinity << 2 | (unsigned)p->end_affinity << 3 |
            (unsigned)p->upstream << 4 | (unsigned)p->backward << 5 | (unsigned)p->end_kind << 6 |
            (unsigned)p->beside << 8};
}

static litryn_authored_edit_post_selection place_selection(const litryn_source_history_place *p)
{
    const unsigned tag = p->tag;
    return (litryn_authored_edit_post_selection){
        .start = p->start,
        .length = p->length,
        .kind = (litryn_authored_edit_post_kind)(tag & 3u),
        .start_affinity = (litryn_authored_edit_affinity)((tag >> 2) & 1u),
        .end_affinity = (litryn_authored_edit_affinity)((tag >> 3) & 1u),
        .upstream = (tag >> 4) & 1u,
        .beside = (tag >> 8) & 1u,
        .backward = (tag >> 5) & 1u,
        .end_kind = (litryn_authored_edit_post_kind)((tag >> 6) & 3u)};
}

/* A caret or selection of the Source pane at `revision` as a step's place, in UTF-16 units from
 * `anchor` to `head`: the page's caret there is that of text restored at it. False where the text
 * has no such place. */
static bool source_place(const litryn_editor_session *s, litryn_u64 revision, size_t anchor,
                         size_t head, litryn_source_history_place *out)
{
    const bool backward = head < anchor;
    size_t start;
    size_t end;
    if (litryn_source_projection_to_byte(s->projection, revision, backward ? head : anchor,
                                         &start) != LITRYN_OK ||
        litryn_source_projection_to_byte(s->projection, revision, backward ? anchor : head, &end) !=
            LITRYN_OK)
    {
        return false;
    }
    const litryn_authored_edit_post_selection at = {.start = start,
                                                    .length = end - start,
                                                    .kind = LITRYN_AUTHORED_EDIT_POST_RESTORED,
                                                    .backward = backward};
    *out = selection_place(&at);
    return true;
}

/* Where the Source pane's caret or selection stands as `c` is given there, false for a command
 * given elsewhere. */
static bool given_in_source(const litryn_editor_session *s, const litryn_editor_command *c,
                            litryn_source_history_place *out)
{
    switch (s->command)
    {
        case LITRYN_EDITOR_SOURCE_EDIT:
            return c->source_places &&
                   source_place(s, c->revision, c->places[0][0], c->places[0][1], out);
        case LITRYN_EDITOR_SET_FORMAT:
        case LITRYN_EDITOR_PARAGRAPH_KIND:
        case LITRYN_EDITOR_PARAGRAPH_LEVEL:
        case LITRYN_EDITOR_ELEMENT_STYLE:
        case LITRYN_EDITOR_TABLE_EDIT:
        case LITRYN_EDITOR_LINK_EDIT:
        case LITRYN_EDITOR_INSERT:
        case LITRYN_EDITOR_REFERENCE:
            return !c->format_visual && source_place(s, c->revision, c->from, c->to, out);
        default:
            return false;
    }
}

/* A paste of what was copied and the newest step then deleted, at the caret that left, is the
 * inverse of that step, as a step of its own: the bytes are as they were, the caret after what
 * came back (EDITING "Copied source"). False where the command is no such paste. */
static bool put_back(litryn_editor_session *s, const litryn_editor_command *c,
                     litryn_live_input_end first, litryn_editor_receipt *receipt)
{
    const litryn_source_edit *edits;
    size_t count;
    unsigned command;
    size_t start;
    size_t length;
    litryn_source_history_place was;
    if (c->typing || litryn_source_history_replay_attachment(s->history, false) ||
        litryn_source_history_replay(s->history, false, &edits, &count, &command) != LITRYN_OK ||
        litryn_source_history_replay_range(s->history, false, &start, &length) != LITRYN_OK ||
        !litryn_source_history_replay_place(s->history, false, &was) ||
        !litryn_live_copied_back(s->live, c->target, was.start, was.length, c->text, first.text,
                                 c->source, first.source))
    {
        return false;
    }
    litryn_authored_edit_post_selection caret = place_selection(&was);
    caret.start += caret.length;
    caret.length = 0;
    caret.start_affinity = caret.end_affinity;
    caret.kind = caret.end_kind;
    caret.backward = false;
    receipt->status = litryn_live_apply(s->live, litryn_live_get(s->live).epoch, c->revision, edits,
                                        count, &receipt->update);
    if (receipt->update.committed)
    {
        litryn_live_restored_caret(s->live, receipt->update.revision, start, start + length);
        litryn_live_restored_place(s->live, caret);
    }
    return true;
}

/* The line of `text` holding `at`: its first byte, or with `end` the byte after its last. */
static size_t line_edge(const litryn_source_text *text, size_t at, bool end)
{
    const unsigned char *const bytes = text->bytes;
    while (end ? at < text->length && bytes[at] != '\n' && bytes[at] != '\r'
               : at && bytes[at - 1] != '\n' && bytes[at - 1] != '\r')
    {
        at = end ? at + 1 : at - 1;
    }
    return at;
}

/* The caret or selection is where `c` says, or in no text. What was set on a paragraph with
 * nothing typed in it is taken back unless it still stands there: on the page at that paragraph's
 * one place, in Source on a line those settings are written on. The bytes are those before the
 * first of them, their steps go, and the page's caret keeps its place in the text. A selection
 * reaching over them leaves them, as a caret there does. */
static litryn_result paragraph_leave(litryn_editor_session *s, const litryn_editor_command *c,
                                     litryn_live_update *update)
{
    litryn_vector bytes = {0};
    litryn_source_history_withdrawal gone = {0};
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_source_history_withdraw(s->history, s->text->bytes, &bytes, &gone)
                       : r;
    s->withdrawn = r == LITRYN_OK ? gone.steps : 0;
    const litryn_live_edit_target *target = c->format_visual ? &c->target : NULL;
    size_t at[2] = {0, 0};
    size_t stands[2] = {gone.place.start, gone.place.start};
    if (r == LITRYN_OK && gone.steps && target)
    {
        litryn_authored_edit_selection now = {0};
        litryn_live_edit_target same;
        r = litryn_live_reveal(s->live,
                               (litryn_live_format_selection){.visual = true, .target = *target},
                               &now, &same);
        at[0] = now.start;
        at[1] = now.start + now.length;
    }
    else if (r == LITRYN_OK && c->from == SIZE_MAX)
    {
        at[0] = at[1] = SIZE_MAX;
    }
    else if (r == LITRYN_OK && gone.steps)
    {
        const size_t from = gone.edit.start;
        const size_t to = from + gone.edit.delete_length;
        r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &at[0]);
        r = r == LITRYN_OK
                ? litryn_source_projection_to_byte(s->projection, c->revision, c->to, &at[1])
                : r;
        stands[0] = line_edge(s->text, from < stands[0] ? from : stands[0], false);
        stands[1] = line_edge(s->text, to > stands[1] ? to : stands[1], true);
    }
    if (r == LITRYN_OK && gone.steps && (at[1] < stands[0] || at[0] > stands[1]))
    {
        if (gone.same)
        {
            litryn_source_history_withdraw_accept(s->history, gone.steps);
        }
        else
        {
            r = litryn_live_config_apply_edits(s->live, c->revision, &gone.edit, 1, target, update);
            r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
        }
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Cut's inverse takes priority, and takes just the first input. The ordinary
 * visual edit owns the joint transaction, its receipt and its Undo positions. */
static size_t visual_command(litryn_editor_session *s, const litryn_editor_command *c,
                             litryn_editor_receipt *receipt, bool formats)
{
    const litryn_live_input input = {.action = c->action,
                                     .taking = c->taking,
                                     .extra = c->repeats,
                                     .text = c->text,
                                     .source = c->source,
                                     .total = {c->length, c->source_length},
                                     .ends = c->cuts};
    if (!formats && put_back(s, c, input.ends ? input.ends[0] : input.total, receipt))
    {
        return 0;
    }
    litryn_live_input_result result;
    receipt->status = litryn_live_apply_inputs(s->live, c->target, &input, &receipt->paste,
                                               &receipt->update, &result);
    receipt->input_trial_bytes = result.trial_bytes;
    receipt->repeated = result.extra;
    return result.inset;
}

litryn_result litryn_editor_session_execute(litryn_editor_session *s,
                                            const litryn_editor_command *c,
                                            litryn_editor_receipt *out)
{
    if (!s || !c || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A name the command leaves NULL is "". */
    litryn_editor_command named = *c;
    named.style = c->style ? c->style : "";
    named.input = c->input ? c->input : "";
    c = &named;
    /* The history's content before this command: a step it adds changes it. */
    const litryn_u64 history_before = litryn_source_history_get(s->history).content;
    size_t input_inset = 0;
    litryn_vector key = {0};
    litryn_result r = litryn_editor_session_signature(s, c, &key);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (c->sequence <= s->sequence)
    {
        r = LITRYN_ERROR_REVISION_MISMATCH;
        for (size_t i = 0; i < s->ack_count; ++i)
        {
            const acknowledgement *a = s->acknowledgements + i;
            if (a->receipt.sequence == c->sequence && a->signature.length == key.length &&
                !memcmp(a->signature.data, key.data, key.length))
            {
                *out = a->receipt;
                out->replayed = true;
                r = LITRYN_OK;
                break;
            }
        }
        litryn_vector_destroy(&key);
        return r;
    }
    litryn_editor_receipt receipt = {.sequence = c->sequence};
    const litryn_live_state state = litryn_live_get(s->live);
    receipt.update.revision = state.revision;
    /* The source byte at which the object in text the command writes starts, once committed. */
    size_t call_at = SIZE_MAX;
    /* A file inserted in the text has a text selection on both sides of its
     * history step. Only a picture placed as an object uses object history. */
    const bool inserting_image =
        c->kind == LITRYN_EDITOR_IMAGE && c->image_operation == LITRYN_PUBLISHING_IMAGE_INSERT;
    s->command = inserting_image ? LITRYN_EDITOR_INSERT : c->kind;
    litryn_live_command_begin(s->live);
    litryn_source_history_place source_before;
    const bool in_source = given_in_source(s, c, &source_before);
    /* Only a typed insertion without a line break, or a typed deletion, continues a typing run; any
     * other change to the source closes it, as a save or export does (EDITOR_APP "Typing and
     * Undo"). A command that fails or changes nothing leaves it as it was. */
    s->typing = 0;
    s->typed = NULL;
    s->typed_length = 0;
    s->deleting = false;
    const void *typed = c->kind == LITRYN_EDITOR_SOURCE_EDIT && c->count == 1 ? c->changes[0].text
                        : c->kind == LITRYN_EDITOR_VISUAL_EDIT                ? c->text
                                                                              : NULL;
    const size_t typed_length = c->kind == LITRYN_EDITOR_SOURCE_EDIT && c->count == 1
                                    ? c->changes[0].length
                                : c->kind == LITRYN_EDITOR_VISUAL_EDIT ? c->length
                                                                       : 0;
    if (c->typing && typed_length && !memchr(typed, '\n', typed_length))
    {
        s->typing = c->typing;
        s->typed = typed;
        s->typed_length = typed_length;
    }
    else if (c->typing && !typed_length && (c->kind != LITRYN_EDITOR_SOURCE_EDIT || c->count == 1))
    {
        s->typing = c->typing;
        s->deleting = true;
    }
    if (c->revision != state.revision)
    {
        receipt.status = LITRYN_ERROR_REVISION_MISMATCH;
    }
    else if (litryn_live_book(s->live) && (!book_admits(c->kind) || book_target_elsewhere(s, c)))
    {
        /* A book's planners read one graph of several files; only the kinds shown to plan the
         * session's own file's bytes run, and only on its own targets (LANGUAGE §7). */
        receipt.status = LITRYN_ERROR_INVALID_ARGUMENT;
        receipt.tree_refusal = LITRYN_PUBLISHING_TREE_INCLUDED;
    }
    else if (plans_from_stand_ins(s, c))
    {
        receipt.status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (c->kind == LITRYN_EDITOR_SOURCE_EDIT)
    {
        receipt.status = source_edit(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_VISUAL_EDIT)
    {
        litryn_editor_typing_formats formats;
        receipt.status = litryn_editor_session_typing_formats(s, c, &formats);
        if (receipt.status == LITRYN_OK)
        {
            input_inset = visual_command(s, c, &receipt, formats.formats.length != 0);
        }
        litryn_editor_session_typing_formats_end(s, &formats);
        if (receipt.update.committed)
        {
            receipt.formats_kept = litryn_live_formats_kept(s->live);
        }
        else if (receipt.status == LITRYN_OK && c->target.anchor != c->target.focus &&
                 (c->length || c->source_length || c->action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK))
        {
            /* The selection shows that text, or is that break, already: the caret stands after it
             * all the same. */
            receipt.status = litryn_live_selection_edge(s->live, c->target, true, &receipt.reveal);
        }
        size_t start = 0;
        size_t length = 0;
        if (receipt.status != LITRYN_OK)
        {
            litryn_editor_session_named_refusal(s, &receipt);
        }
        /* A key that selected a call standing apart instead of taking it: the page's selection
         * over it and its range in Source. */
        else if (!receipt.update.committed &&
                 litryn_live_edit_selected(s->live, &receipt.reveal, &start, &length))
        {
            litryn_editor_session_named_range(s, litryn_live_get(s->live).revision, start, length,
                                              &receipt);
        }
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_DUPLICATE || c->kind == LITRYN_EDITOR_STYLE_DELETE)
    {
        receipt.status = litryn_editor_session_style_copy_or_delete(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_CREATE)
    {
        receipt.status = litryn_editor_session_style_create_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_STYLE_PROPERTY ||
             c->kind == LITRYN_EDITOR_STYLE_COMPOSITION)
    {
        receipt.status =
            c->kind == LITRYN_EDITOR_STYLE_COMPOSITION && c->length
                ? litryn_editor_session_amounts_style_command(s, c, &receipt)
                : litryn_editor_session_style_declaration_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_STYLE)
    {
        receipt.status = litryn_editor_session_story_style_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_COMPOSITION)
    {
        receipt.status = litryn_editor_session_story_composition_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY)
    {
        receipt.status = litryn_editor_session_frame_geometry_command(s, c, &receipt.update);
    }
    else if (s->command == LITRYN_EDITOR_IMAGE &&
             c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE)
    {
        receipt.status = litryn_editor_session_image_group_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_IMAGE || c->kind == LITRYN_EDITOR_INSERT ||
             c->kind == LITRYN_EDITOR_REFERENCE)
    {
        receipt.status =
            s->command == LITRYN_EDITOR_IMAGE
                ? litryn_live_image_apply(s->live, state.epoch, c->revision, c->image_operation,
                                          c->image, c->text, c->length, &receipt.update,
                                          c->compact_source, c->given, &call_at)
                : litryn_editor_session_insert_command(s, c, &receipt);
        if (c->kind == LITRYN_EDITOR_IMAGE && receipt.status != LITRYN_OK && c->length &&
            !receipt.refusal_problem && !receipt.edit_refusal)
        {
            receipt.refusal_problem =
                litryn_live_file_problem(s->allocator, NULL, c->text, c->length);
        }
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_TREE)
    {
        receipt.status = litryn_editor_session_tree_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        receipt.status =
            litryn_editor_session_flow_set_command(s, c, &receipt.update, &receipt.refusal_problem);
    }
    else if (c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        receipt.status = litryn_editor_session_figure_set_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY)
    {
        receipt.status =
            c->furniture_field == 9
                ? litryn_editor_session_exceptions_command(s, c, &receipt)
                : litryn_editor_session_document_identity_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        receipt.status = litryn_editor_session_non_printing_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_NUMBERING)
    {
        receipt.status = litryn_editor_session_page_numbering_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_MARGIN_TEXT)
    {
        receipt.status = litryn_editor_session_margin_text_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_MARGIN_TYPED)
    {
        receipt.status = litryn_editor_session_margin_typed_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        receipt.status = litryn_editor_session_counter_style_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC_PAINT)
    {
        receipt.status = litryn_editor_session_graphic_paint_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC_LINE)
    {
        receipt.status = litryn_editor_session_graphic_line_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        receipt.status = litryn_editor_session_decoration_field_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_BOX_EDIT)
    {
        receipt.status =
            litryn_editor_session_box_edit_command(s, c, &receipt.update, &receipt.refusal_problem);
    }
    else if (c->kind == LITRYN_EDITOR_LABEL_RENAME)
    {
        receipt.status = litryn_editor_session_label_rename_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_VALUE_FIX ||
             c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_USE_INPUT ||
             c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        receipt.status = litryn_editor_session_value_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC)
    {
        receipt.status = litryn_editor_session_graphic_command(s, c, &receipt.update, &call_at);
    }
    else if (c->kind == LITRYN_EDITOR_FREE_MOVE)
    {
        receipt.status = litryn_editor_session_free_move_command(s, c, &receipt.update, &call_at);
    }
    else if (c->kind == LITRYN_EDITOR_TEXT_OBJECT_SET)
    {
        receipt.status = litryn_editor_session_text_object_set_command(s, c, &receipt, &call_at);
    }
    else if (c->kind == LITRYN_EDITOR_TEXT_OBJECT_MOVE)
    {
        receipt.status =
            litryn_editor_session_text_object_move_command(s, c, &receipt.update, &call_at);
    }
    else if (c->kind == LITRYN_EDITOR_TEXT_OBJECT_DELETE)
    {
        receipt.status = litryn_editor_session_text_object_delete_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        receipt.status = litryn_editor_session_decorations_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        receipt.status = litryn_editor_session_page_order_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        receipt.status = litryn_editor_session_frame_thread_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_PAGE_CREATE ||
             c->kind == LITRYN_EDITOR_FRAME_PROPERTIES)
    {
        receipt.status = litryn_editor_session_frame_record_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_FIT)
    {
        receipt.status = litryn_editor_session_frame_fit_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_SET_LANGUAGE)
    {
        receipt.status = litryn_editor_session_language_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_COMPOSITION_RECORD)
    {
        receipt.status = litryn_editor_session_composition_record(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_COMPOSITION)
    {
        receipt.status = litryn_editor_session_composition_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_FORMAT || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_KIND ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        receipt.status = litryn_editor_session_format_command(s, c, true, &receipt);
        if (receipt.update.committed && receipt.format.empty)
        {
            /* What is given in Source is seen there, whatever the page shows. */
            litryn_source_history_set_empty(s->history, s->text->bytes,
                                            receipt.format.empty == LITRYN_LIVE_EMPTY_LASTING ||
                                                !c->format_visual);
        }
    }
    else if (c->kind == LITRYN_EDITOR_PARAGRAPH_LEAVE)
    {
        receipt.status = paragraph_leave(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PARAGRAPH_LEVEL)
    {
        receipt.status = litryn_editor_session_paragraph_level_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_ELEMENT_STYLE)
    {
        receipt.status = litryn_editor_session_element_style_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_TABLE_EDIT)
    {
        receipt.status = litryn_editor_session_table_edit_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_LINK_EDIT)
    {
        receipt.status = litryn_editor_session_link_edit_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_EXPORT_SNAPSHOT)
    {
        receipt.status = export_snapshot(s, &receipt.snapshot);
        s->typing_run = receipt.status == LITRYN_OK ? 0 : s->typing_run;
    }
    else if (c->kind == LITRYN_EDITOR_MARK_SNAPSHOT)
    {
        receipt.status = mark_snapshot(s, c->snapshot, c->saved);
        s->typing_run = receipt.status == LITRYN_OK ? 0 : s->typing_run;
    }
    else if (c->kind == LITRYN_EDITOR_REPLACE_DOCUMENT)
    {
        /* Worker has staged a complete candidate. Record this lifecycle intent
         * before it can replace the current owner; failure still consumes its
         * identity without changing source/history or discarding the document. */
        receipt.status = (litryn_result)c->from;
    }
    else if (c->kind == LITRYN_EDITOR_TRUST)
    {
        /* Bound to the Lua reached now: another digest asks again (litryn_live_trust). */
        receipt.status = litryn_live_trust(s->live);
    }
    else
    {
        const litryn_source_edit *edits = NULL;
        size_t count = 0;
        unsigned command = 0;
        receipt.status = litryn_source_history_replay(s->history, c->kind == LITRYN_EDITOR_REDO,
                                                      &edits, &count, &command);
        size_t restore_start = 0;
        size_t restore_length = 0;
        if (receipt.status == LITRYN_OK)
        {
            receipt.status = litryn_source_history_replay_range(
                s->history, c->kind == LITRYN_EDITOR_REDO, &restore_start, &restore_length);
        }
        /* Where the caret or selection stood beside the step, which Undo and Redo return to
         * (EDITING "Undo and Redo"); an object's step reveals its object instead. */
        const size_t text_start = restore_start;
        const size_t text_length = restore_length;
        litryn_source_history_place place;
        const bool selected =
            receipt.status == LITRYN_OK && !object_step(command) &&
            litryn_source_history_replay_place(s->history, c->kind == LITRYN_EDITOR_REDO, &place);
        /* Object steps skip the lookup, and a text step may hold no place. Decode only a
         * returned place, once for both views. */
        litryn_authored_edit_post_selection at = {0};
        if (selected)
        {
            at = place_selection(&place);
            restore_start = place.start;
            restore_length = place.length;
        }
        if (receipt.status == LITRYN_OK)
        {
            /* The exact inverse of an accepted edit: it restores bytes that were there, so a
             * comment it brings back was already one. A book step restores its other files too,
             * each only while its bytes are still those the step left. */
            receipt.status = replay_step(s, state.epoch, c->revision, c->kind == LITRYN_EDITOR_REDO,
                                         edits, count, &receipt.update);
            receipt.history_object = object_step(command);
            if (receipt.update.committed &&
                litryn_editor_session_named_range(s, receipt.update.revision, restore_start,
                                                  restore_length, &receipt) &&
                selected && at.backward)
            {
                const size_t end = receipt.selection_to;
                receipt.selection_to = receipt.selection_from;
                receipt.selection_from = end;
            }
            if (receipt.update.committed)
            {
                /* The page's caret too, so both views show the same place: at the restored text's
                 * end where the step holds no place or the place has no stop now. */
                litryn_live_restored_caret(s->live, receipt.update.revision, text_start,
                                           text_start + text_length);
                if (selected && at.kind == LITRYN_AUTHORED_EDIT_POST_RESTORED)
                {
                    litryn_live_restored_caret(s->live, receipt.update.revision, place.start,
                                               place.start + place.length);
                }
                else if (selected)
                {
                    litryn_live_restored_place(s->live, at);
                }
            }
        }
    }
    if (receipt.update.committed && c->kind != LITRYN_EDITOR_UNDO &&
        c->kind != LITRYN_EDITOR_REDO && c->kind != LITRYN_EDITOR_PARAGRAPH_LEAVE)
    {
        litryn_authored_edit_post_selection from = litryn_live_before(s->live);
        if (c->kind == LITRYN_EDITOR_VISUAL_EDIT &&
            (c->action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ||
             c->action == LITRYN_LIVE_EDIT_DELETE_FORWARD))
        {
            /* Its range runs from the caret to the stop the key reaches. */
            from.start += from.backward ? from.length : 0;
            from.start_affinity = from.backward ? from.end_affinity : from.start_affinity;
            from.kind = from.backward ? from.end_kind : from.kind;
            from.end_kind = from.kind;
            from.length = 0;
            from.backward = false;
        }
        const litryn_authored_edit_post_selection to = litryn_live_post(s->live);
        litryn_source_history_place before = selection_place(&from);
        litryn_source_history_place after = selection_place(&to);
        bool had = from.source_id.value && from.revision == state.revision;
        bool has = to.source_id.value && to.revision == receipt.update.revision;
        if (in_source)
        {
            had = true;
            before = source_before;
        }
        /* A command in Source may leave its selection in the reply alone,
         * for example when it changes the options of an enclosing element. */
        if (in_source && !has && receipt.has_selection)
        {
            has = source_place(s, receipt.update.revision, receipt.selection_from,
                               receipt.selection_to, &after);
        }
        if (c->source_places)
        {
            has =
                source_place(s, receipt.update.revision, c->places[1][0], c->places[1][1], &after);
        }
        litryn_source_history_places(s->history, history_before, had ? &before : NULL,
                                     has ? &after : NULL, input_inset);
    }
    if (receipt.update.committed)
    {
        receipt.patch = s->patch;
    }
    /* That object by where its call starts in the projection of the revision committed. */
    size_t units = 0;
    if (receipt.status == LITRYN_OK && receipt.update.committed && call_at != SIZE_MAX &&
        litryn_source_projection_to_utf16(s->projection, receipt.update.revision, call_at,
                                          &units) == LITRYN_OK)
    {
        receipt.written_object_start = units + 1;
    }
    s->typing = 0;
    s->typed = NULL;
    s->typed_length = 0;
    if (receipt.status == LITRYN_ERROR_RELATIONSHIP)
    {
        receipt.tree_refusal = LITRYN_PUBLISHING_TREE_RELATIONSHIP;
    }
    receipt.content = litryn_source_history_get(s->history).content;
    /* All acknowledgement storage was reserved before the operation. */
    /* Older receipts leave until the newest fits the budget; one larger than it is kept alone. */
    while (s->ack_count &&
           (s->ack_count == LITRYN_EDITOR_ACK_COUNT || s->ack_bytes > LITRYN_EDITOR_ACK_BYTES ||
            key.capacity > LITRYN_EDITOR_ACK_BYTES - s->ack_bytes))
    {
        s->ack_bytes -= s->acknowledgements[0].signature.capacity;
        litryn_vector_destroy(&s->acknowledgements[0].signature);
        --s->ack_count;
        memmove(s->acknowledgements, s->acknowledgements + 1,
                s->ack_count * sizeof(acknowledgement));
    }
    s->acknowledgements[s->ack_count++] = (acknowledgement){key, receipt};
    s->ack_bytes += key.capacity;
    s->sequence = c->sequence;
    *out = receipt;
    return LITRYN_OK;
}

litryn_live_state litryn_editor_session_state(const litryn_editor_session *s)
{
    return litryn_live_get(s ? s->live : NULL);
}

litryn_source_history_info litryn_editor_session_history(const litryn_editor_session *s)
{
    return litryn_source_history_get(s ? s->history : NULL);
}

litryn_source_projection_info litryn_editor_session_projection(const litryn_editor_session *s)
{
    return litryn_source_projection_get(s ? s->projection : NULL);
}

litryn_result litryn_editor_session_atoms(const litryn_editor_session *s, size_t first,
                                          size_t count, litryn_source_projection_atom *out)
{
    const litryn_source_projection_info info = litryn_editor_session_projection(s);
    return s ? litryn_source_projection_atoms(s->projection, info.revision, first, count, out)
             : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_source_eol litryn_editor_session_eol(const litryn_editor_session *s)
{
    return s ? s->eol : LITRYN_SOURCE_EOL_LF;
}

litryn_u64 litryn_editor_session_sequence(const litryn_editor_session *s)
{
    return s ? s->sequence : 0;
}

/* Nothing can execute without a \\lua island, so a document without one needs no
 * authorization. A literal group that merely spells \\lua errs toward asking. */
/* Whether the `\\command` at `at` may hold Lua. Only a balanced argument list with no comment,
 * long bracket or unclosed string, followed by no `{`, proves a value function; anything else
 * counts as Lua, so trust is never skipped by mistake. */
static bool command_may_hold_lua(const unsigned char *bytes, size_t length, size_t at)
{
    size_t i = at + 8;
    if (i >= length || bytes[i] != '(')
    {
        return true;
    }
    size_t depth = 0;
    for (; i < length; ++i)
    {
        const unsigned char c = bytes[i];
        if (c == '"')
        {
            for (++i; i < length && bytes[i] != '"'; ++i)
            {
                i += bytes[i] == '\\' ? 1u : 0u;
            }
            if (i >= length)
            {
                return true;
            }
        }
        else if ((c == '-' && i + 1 < length && bytes[i + 1] == '-') ||
                 (c == '[' && i + 1 < length && bytes[i + 1] == '['))
        {
            return true;
        }
        else if (c == '(' || c == '[')
        {
            ++depth;
        }
        else if (c == ')' || c == ']')
        {
            if (--depth == 0)
            {
                break;
            }
        }
    }
    for (++i; i < length &&
              (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n');
         ++i)
    {
    }
    return i >= length ? depth != 0 : bytes[i] == '{' || depth != 0;
}

/* Whether a file's bytes may hold Lua: a root \\lua of helpers or a \\command body (a value:
 * command has none); *uses when they may \\use a library or \\include a file. */
bool litryn_editor_session_bytes_hold_lua(const unsigned char *bytes, size_t length, bool *uses)
{
    /* Only a backslash starts either: the scan steps from one to the next. */
    for (size_t i = 0; i + 4 <= length; ++i)
    {
        const unsigned char *at = memchr(bytes + i, '\\', length - 3 - i);
        if (!at)
        {
            break;
        }
        i = (size_t)(at - bytes);
        /* A file an \\include names may \\use a library too (LANGUAGE §7). */
        *uses |= !memcmp(bytes + i + 1, "use", 3) ||
                 (i + 8 <= length && !memcmp(bytes + i + 1, "include", 7));
        if (!memcmp(bytes + i + 1, "lua", 3) ||
            (i + 8 <= length && !memcmp(bytes + i + 1, "command", 7) &&
             command_may_hold_lua(bytes, length, i)))
        {
            return true;
        }
    }
    return false;
}

/* One grant covers the book (LANGUAGE §7): the document's own bytes and every
 * file of its bank, whatever declaration names it: a library's setup and Lua commands, and an
 * included file's or a book's main file's bytes, read as the document's are. */
static bool session_authorized(const litryn_editor_session *s)
{
    if (litryn_live_trusted(s->live))
    {
        return true;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    bool uses = false;
    if (litryn_editor_session_bytes_hold_lua(bytes, length, &uses))
    {
        return false;
    }
    /* A file of a book reads its book's files even when it names none of them itself. */
    const litryn_library_bank *bank =
        uses || litryn_live_book(s->live) ? litryn_live_libraries(s->live) : NULL;
    for (size_t i = 0; i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        if (litryn_library_bank_at(bank, i, &path, &module) != LITRYN_OK)
        {
            return false;
        }
        const litryn_library_view view = litryn_library_module_view(module);
        if (litryn_authored_handle_is_valid(view.setup) ||
            litryn_command_manifest_has_lua(view.manifest))
        {
            return false;
        }
        const size_t file_length = litryn_source_length(view.source);
        unsigned char *file = NULL;
        bool held = file_length != 0; /* Unread: not authorized. */
        if (file_length &&
            litryn_allocate(s->allocator, file_length, 1, (void **)&file) == LITRYN_OK)
        {
            bool nested = false;
            held = litryn_source_copy(view.source, litryn_source_revision(view.source), 0,
                                      file_length, file) != LITRYN_OK ||
                   litryn_editor_session_bytes_hold_lua(file, file_length, &nested);
            litryn_deallocate(s->allocator, file, file_length, 1);
        }
        if (held)
        {
            return false;
        }
    }
    return true;
}

bool litryn_editor_session_authorized(const litryn_editor_session *s)
{
    return s && session_authorized(s);
}

bool litryn_editor_session_trusted(const litryn_editor_session *s)
{
    return s && litryn_live_trusted(s->live);
}

const unsigned char *litryn_editor_session_bytes(const litryn_editor_session *s, size_t *length)
{
    if (!s || !length)
    {
        return NULL;
    }
    *length = s->text->length;
    return s->text->bytes;
}

static litryn_result prepare_publication(litryn_editor_session *s, const char *story_id,
                                         litryn_live_report *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* An untrusted document composes too, each Lua call a needs-trust stand-in (LANGUAGE
     * §9, litryn_document_request.untrusted); facts, preflight and proof stay refused. */
    if (s->generation == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result frontend = litryn_live_frontend_prepare(s->live);
    if (frontend != LITRYN_OK)
    {
        return frontend;
    }
    /* Syntax problems stand in where they are; the document composes (LANGUAGE "Problems and
     * their stand-ins"). */
    litryn_live_discard(s->live);
    const litryn_live_state state = litryn_live_get(s->live);
    ++s->generation;
    litryn_result r =
        story_id ? litryn_live_prepare_story(s->live, state.epoch, state.revision, s->generation,
                                             story_id, out)
                 : litryn_live_prepare(s->live, state.epoch, state.revision, s->generation, out);
    if (r == LITRYN_OK && out->phase == LITRYN_LIVE_READY && out->status == LITRYN_OK)
    {
        r = litryn_live_adopt(s->live, state.epoch, state.revision, s->generation,
                              out->publication);
    }
    return r;
}

litryn_result litryn_editor_session_prepare(litryn_editor_session *s, litryn_live_report *out)
{
    return prepare_publication(s, NULL, out);
}

litryn_result litryn_editor_session_prepare_story(litryn_editor_session *s, litryn_u64 revision,
                                                  const char *story_id, litryn_live_report *out)
{
    if (!s || !story_id || !*story_id)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_live_get(s->live).revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return prepare_publication(s, story_id, out);
}

litryn_result litryn_editor_session_snapshot(const litryn_editor_session *s,
                                             litryn_live_snapshot *out)
{
    return s ? litryn_live_snapshot_get(s->live, false, out) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_entry_bytes(litryn_editor_session *s,
                                                const litryn_section_segment *segment, size_t entry,
                                                const unsigned char **bytes)
{
    return s ? litryn_live_entry_bytes(s->live, segment, entry, bytes)
             : LITRYN_ERROR_INVALID_ARGUMENT;
}

void litryn_editor_session_release_paint(litryn_editor_session *s)
{
    if (s)
    {
        litryn_live_release_paint(s->live);
    }
}
