#include "editor_session.h"
#include "authored_value.h"
#include "command_manifest.h"
#include "counter_format.h"
#include "document_config.h"
#include "document_literals.h"
#include "font_resources.h"
#include "image_colour.h"
#include "jpeg.h"
#include "library.h"
#include "litryn/vector.h"
#include "math_layout.h"
#include "pdf.h"
#include "presentation_value.h"
#include "preview_policy.h"
#include "scope_names.h"
#include "semantic_flow.h"
#include "svg.h"
#include "table_edit.h"
#include "tiff.h"
#include "unicode_word.h"
#include "utf8.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LITRYN_EDITOR_ACK_COUNT 8u
/* The store of past receipts, for lost-response replay; a single command has no size bound. */
#define LITRYN_EDITOR_ACK_BYTES 4194304u
#define LITRYN_EDITOR_PROJECTION_BYTES SIZE_MAX

typedef struct acknowledgement
{
    litryn_vector signature;
    litryn_editor_receipt receipt;
} acknowledgement;

/* Where a typing run stands in its words (EDITOR_APP "Typing and Undo"). */
typedef enum typing_state
{
    TYPING_START, /* No letter yet. */
    TYPING_WORD,  /* The last scalar typed after a letter was a letter. */
    TYPING_ENDED  /* A space or punctuation followed a letter: the next letter opens a step. */
} typing_state;

typedef struct preparation
{
    litryn_source_history_entry *entry;
    litryn_source_projection *projection;
    unsigned char *bytes;
    size_t length;
    litryn_source_projection_patch patch;
    bool typed;   /* A typed insertion: the run stands at typing_end, typing_state. */
    bool deleted; /* A typed deletion: the run's newest step deleted, standing at typing_end. */
    size_t typing_end;
    typing_state typing_state;
} preparation;

typedef struct checkpoint
{
    unsigned char *bytes;
    size_t length;
    litryn_u64 token;
    litryn_u64 revision;
} checkpoint;

struct litryn_editor_session
{
    litryn_allocator allocator;
    litryn_live_session *live;
    /* Restricted faces the person holds a licence to embed, by their files' SHA-256s, 32 bytes
     * each (litryn_editor_session_embedding_licensed): the host's, never the document's. */
    litryn_vector licensed;
    litryn_source_history *history;
    litryn_source_projection *projection;
    unsigned char *bytes;
    size_t length;
    size_t source_limit;
    size_t edit_limit;
    litryn_source_eol eol;
    litryn_u64 generation;
    litryn_u64 sequence;
    acknowledgement acknowledgements[LITRYN_EDITOR_ACK_COUNT];
    size_t ack_count;
    size_t ack_bytes;
    litryn_editor_command_kind command;
    checkpoint pending_export;
    checkpoint saved;
    checkpoint exported;
    litryn_u64 snapshot_sequence;
    litryn_source_projection_patch patch;
    /* The open typing run (EDITOR_APP "Typing and Undo"): the client's name for it (0 none), the
     * history content its newest step left, the byte where its text ends (or its deletions stand)
     * and its words' state, and whether its newest step deleted. */
    litryn_u64 typing_run;
    litryn_u64 typing_content;
    size_t typing_end;
    typing_state typing_state;
    bool typing_deleted;
    /* The command being executed when it is a typed insertion (its run and text) or a typed
     * deletion (its run, `deleting`). */
    litryn_u64 typing;
    const unsigned char *typed;
    size_t typed_length;
    bool deleting;
    /* The declared languages last read (litryn_editor_session_languages), kept while the bytes
     * around every `language` in the main file (languages_key) and the project's files
     * (languages_files, their generation) are as they were. */
    bool languages_known;
    litryn_u64 languages_files;
    litryn_vector languages_key, languages;
};

static void checkpoint_clear(litryn_editor_session *s, checkpoint *p)
{
    litryn_deallocate(s->allocator, p->bytes, p->length + 1, 1);
    *p = (checkpoint){0};
}

static litryn_result export_snapshot(litryn_editor_session *s, litryn_u64 *out)
{
    if (s->snapshot_sequence == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    litryn_result r = litryn_allocate(s->allocator, s->length + 1, 1, &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memcpy(memory, s->bytes, s->length);
    ((unsigned char *)memory)[s->length] = 0;
    checkpoint_clear(s, &s->pending_export);
    s->pending_export =
        (checkpoint){memory, s->length, ++s->snapshot_sequence, litryn_live_get(s->live).revision};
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
    checkpoint_clear(s, destination);
    *destination = s->pending_export;
    s->pending_export = (checkpoint){0};
    return LITRYN_OK;
}

litryn_editor_checkpoint_info litryn_editor_session_checkpoints(const litryn_editor_session *s)
{
    if (!s)
    {
        return (litryn_editor_checkpoint_info){0};
    }
    return (litryn_editor_checkpoint_info){
        .saved = s->saved.token && s->saved.length == s->length &&
                 !memcmp(s->saved.bytes, s->bytes, s->length),
        .exported = s->exported.token && s->exported.length == s->length &&
                    !memcmp(s->exported.bytes, s->bytes, s->length),
        .saved_revision = s->saved.revision,
        .exported_revision = s->exported.revision,
        .storage_bytes = (s->saved.token ? s->saved.length + 1 : 0) +
                         (s->exported.token ? s->exported.length + 1 : 0) +
                         (s->pending_export.token ? s->pending_export.length + 1 : 0)};
}

/* Whether problem `hint` at `start`, `length` of the main file is an issue lowering located, listed
 * already. */
static bool lowering_found(const litryn_authored_result *authored, litryn_publishing_hint hint,
                           size_t start, size_t length)
{
    const size_t nodes = authored ? litryn_authored_result_node_count(authored) : 0;
    for (size_t i = 0; i < nodes && hint != LITRYN_PUBLISHING_HINT_NONE; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(authored, node, &info) != LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < info.issue_count; ++k)
        {
            litryn_authored_issue issue;
            if (litryn_authored_result_issue(authored, node, k, &issue) == LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin &&
                !issue.origin.source_entry && litryn_publishing_lowering_hint(issue.code) == hint &&
                issue.origin.start == start && issue.origin.length == length)
            {
                return true;
            }
        }
    }
    return false;
}

size_t litryn_editor_session_problems_from(const litryn_editor_session *s,
                                           const litryn_live_report *report, size_t first,
                                           litryn_editor_problem *out, size_t capacity)
{
    if (!s || !out || !capacity)
    {
        return 0;
    }
    size_t count = 0;
    size_t seen = 0; /* Valid problems before this window are counted and skipped. */
    const size_t syntax = litryn_live_syntax_problem_count(s->live);
    const litryn_u64 revision = litryn_live_get(s->live).revision;
    for (size_t i = 0; i < syntax && count < capacity; ++i)
    {
        litryn_syntax_diagnostic diagnostic;
        litryn_editor_problem p = {0};
        if (litryn_live_syntax_problem(s->live, i, &diagnostic) == LITRYN_OK &&
            diagnostic.start <= s->length && diagnostic.length <= s->length - diagnostic.start &&
            litryn_source_projection_to_utf16(s->projection, revision, diagnostic.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(
                s->projection, revision, diagnostic.start + diagnostic.length, &p.to) == LITRYN_OK)
        {
            p.code = (size_t)diagnostic.code;
            p.source_start = diagnostic.start;
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    /* What lowering located in the text, each standing in where it is (LANGUAGE "Problems and
     * their stand-ins"). */
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    const size_t nodes = authored ? litryn_authored_result_node_count(authored) : 0;
    for (size_t i = 0; i < nodes && count < capacity; ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(authored, node, &info) != LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < info.issue_count && count < capacity; ++k)
        {
            litryn_authored_issue issue;
            litryn_editor_problem p = {0};
            if (litryn_authored_result_issue(authored, node, k, &issue) == LITRYN_OK &&
                issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING && issue.has_origin &&
                !issue.origin.source_entry && issue.origin.start <= s->length &&
                issue.origin.length <= s->length - issue.origin.start &&
                litryn_source_projection_to_utf16(s->projection, revision, issue.origin.start,
                                                  &p.from) == LITRYN_OK &&
                litryn_source_projection_to_utf16(s->projection, revision,
                                                  issue.origin.start + issue.origin.length,
                                                  &p.to) == LITRYN_OK)
            {
                p.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                         (size_t)litryn_publishing_lowering_hint(issue.code);
                p.source_start = issue.origin.start;
                if (seen++ >= first)
                {
                    out[count++] = p;
                }
            }
        }
    }
    /* What the graph left out and composition stood in to compose the rest (LANGUAGE "Problems
     * and their stand-ins"); one in an included file at its \\include. */
    for (size_t i = 0; i < litryn_live_composed_problem_count(s->live) && count < capacity; ++i)
    {
        const litryn_publishing_problem *problem = litryn_live_composed_problem(s->live, i);
        const litryn_library_include *file =
            litryn_library_book_file(litryn_live_book(s->live), problem->origin);
        const litryn_authored_origin at =
            file ? litryn_library_book_place(litryn_live_book(s->live), problem->origin)
                 : problem->origin;
        litryn_editor_problem p = {.code =
                                       LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (size_t)problem->hint,
                                   .marked = problem->marked,
                                   .page = problem->mark_page,
                                   .frame = problem->mark_frame,
                                   .source_start = file ? SIZE_MAX : at.start};
        memcpy(p.box, problem->mark, sizeof(p.box));
        if ((file || !at.source_entry) && at.start <= s->length &&
            at.length <= s->length - at.start && problem->hint != LITRYN_PUBLISHING_HINT_NONE &&
            (file || !lowering_found(authored, problem->hint, at.start, at.length)) &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length,
                                              &p.to) == LITRYN_OK)
        {
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    if (report && report->revision == revision && report->native_has_origin && count < capacity &&
        !lowering_found(authored, report->publishing_hint, report->native_origin_start,
                        report->native_origin_length) &&
        report->native_origin_start <= s->length &&
        report->native_origin_length <= s->length - report->native_origin_start)
    {
        litryn_editor_problem p = {.code = report->publishing_hint != LITRYN_PUBLISHING_HINT_NONE
                                               ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                     (size_t)report->publishing_hint
                                               : 1000 + (size_t)report->phase,
                                   .source_start = report->native_origin_start};
        if (litryn_source_projection_to_utf16(s->projection, revision, report->native_origin_start,
                                              &p.from) == LITRYN_OK &&
            litryn_source_projection_to_utf16(
                s->projection, revision, report->native_origin_start + report->native_origin_length,
                &p.to) == LITRYN_OK)
        {
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    /* Without the report, the current composition's, as export asks (located_error). */
    size_t issue_count = 0;
    const litryn_semantic_issue *issues =
        report ? (report->revision == revision ? report->semantic_issues : NULL)
               : litryn_live_composed_issues(s->live, &issue_count);
    if (report && issues)
    {
        issue_count = report->semantic_issue_count;
    }
    for (size_t i = 0; issues && count < capacity && i < issue_count; ++i)
    {
        const litryn_semantic_issue *issue = &issues[i];
        litryn_editor_problem p = {.code = litryn_semantic_issue_code(issue)};
        /* In an included file: at its \\include, never at that file's offsets here. */
        const litryn_library_include *file =
            litryn_library_book_file(litryn_live_book(s->live), issue->origin);
        const litryn_authored_origin at =
            file ? litryn_library_book_place(litryn_live_book(s->live), issue->origin)
                 : issue->origin;
        p.source_start = file ? SIZE_MAX : at.start;
        if ((file || !at.source_entry) && at.start <= s->length &&
            at.length <= s->length - at.start &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length,
                                              &p.to) == LITRYN_OK)
        {
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    /* Warnings last, by their own code range: they never block (LANGUAGE §12). */
    for (size_t i = 0;
         report && report->revision == revision && count < capacity && i < report->warning_count;
         ++i)
    {
        const litryn_publishing_warning *w = &report->warnings[i];
        litryn_editor_problem p = {.code = LITRYN_PUBLISHING_WARNING_BASE + (size_t)w->kind};
        /* In an included file: at its \\include, as its errors stand. */
        const litryn_library_include *file =
            litryn_library_book_file(litryn_live_book(s->live), w->origin);
        const litryn_authored_origin at =
            file ? litryn_library_book_place(litryn_live_book(s->live), w->origin) : w->origin;
        p.source_start = file ? SIZE_MAX : at.start;
        if ((file || !at.source_entry) && at.start <= s->length &&
            at.length <= s->length - at.start &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length,
                                              &p.to) == LITRYN_OK)
        {
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    return count;
}

size_t litryn_editor_session_problem_note(const litryn_editor_session *s,
                                          const litryn_editor_problem *problem, char *note,
                                          size_t capacity)
{
    if (!s || !problem || !note || capacity < LITRYN_EDITOR_PROBLEM_NOTE_BYTES)
    {
        return 0;
    }
    note[0] = 0;
    const size_t code = problem->code;
    const bool valued =
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_KIND ||
        code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_VALUE_CONTEXT;
    if (!valued || problem->source_start > s->length ||
        !litryn_scope_option_takes(s->bytes, s->length, problem->source_start, note, capacity))
    {
        note[0] = 0;
        return 0;
    }
    return strlen(note);
}

static void discard(litryn_editor_session *s, preparation *p)
{
    if (!p)
    {
        return;
    }
    litryn_source_history_discard(p->entry);
    litryn_source_projection_destroy(p->projection);
    litryn_deallocate(s->allocator, p->bytes, p->length + 1, 1);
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

/* A typed insertion's Undo steps (EDITOR_APP "Typing and Undo"): it joins the run's newest step
 * when it continues the run (the same run, nothing else since, starting where the run's text
 * ends), and a letter typed after a space or punctuation that followed a letter opens a step of
 * its own. Cuts fall in the insertion where the typed text's scalars stand: its own bytes, a mark
 * the source escapes or a space spelled \space{}; an insertion spelled otherwise is not cut, and
 * then joins nothing if it would be. Past the history's limits the edit is one step of its own. */
static litryn_result typed_prepare(litryn_editor_session *s, const litryn_source *source,
                                   const litryn_source_edit *edit, size_t *end, typing_state *state,
                                   litryn_source_history_entry **out)
{
    static const unsigned char space[] = "\\space{}";
    const litryn_source_history_info info = litryn_source_history_get(s->history);
    bool join = s->typing_run == s->typing && info.content == s->typing_content && info.cursor &&
                info.cursor == info.steps && !s->typing_deleted && !edit->delete_length &&
                edit->start == s->typing_end;
    typing_state at = join ? s->typing_state : TYPING_START;
    if (s->typed_length >= SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t *cuts = NULL;
    litryn_result r = litryn_allocate(s->allocator, (s->typed_length + 1) * sizeof(size_t),
                                      _Alignof(size_t), (void **)&cuts);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Formatting a deletion took away, written again around the typed text
     * (litryn_live_keep_style): the text stands between its headers and closers, and the run goes
     * on inside them. */
    size_t open = 0, close = 0;
    litryn_live_kept_spelling(s->live, &open, &close);
    const unsigned char *insert = (const unsigned char *)edit->insert + open;
    const size_t inserted = edit->insert_length - open - close;
    size_t count = 0;
    bool aligned = true;
    bool opens = false; /* A letter after an ended word, which opens a step. */
    size_t b = 0;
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
            if (b)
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
        else if (aligned && s->typed[t] == ' ' && inserted - b >= sizeof(space) - 1 &&
                 !memcmp(insert + b, space, sizeof(space) - 1))
        {
            b += sizeof(space) - 1;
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
                                            (unsigned)s->command, join, cuts, count, out);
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
    const bool replay = s->command == LITRYN_EDITOR_UNDO || s->command == LITRYN_EDITOR_REDO;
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
        if (r == LITRYN_OK && typed)
        {
            r = typed_prepare(s, source, edits, &typing_end, &state, &entry);
        }
        else if (r == LITRYN_OK && deleted && s->typing_run == s->typing && s->typing_deleted &&
                 info.content == s->typing_content &&
                 (edits[0].start == s->typing_end ||
                  edits[0].start + edits[0].delete_length == s->typing_end))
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
                       .length = litryn_source_length(source),
                       .typed = typed,
                       .deleted = deleted,
                       .typing_end = deleted ? edits[0].start : typing_end,
                       .typing_state = state};
    for (size_t i = 0; i < count; ++i)
    {
        p->length = p->length - edits[i].delete_length + edits[i].insert_length;
    }
    memory = NULL;
    r = litryn_allocate(s->allocator, p->length + 1, 1, &memory);
    p->bytes = memory;
    size_t old_at = 0;
    size_t new_at = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t end = i == count ? litryn_source_length(source) : edits[i].start;
        r = litryn_source_copy(source, litryn_source_revision(source), old_at, end - old_at,
                               p->bytes + new_at);
        new_at += end - old_at;
        if (i != count)
        {
            if (edits[i].insert_length)
            {
                memcpy(p->bytes + new_at, edits[i].insert, edits[i].insert_length);
            }
            new_at += edits[i].insert_length;
            old_at = end + edits[i].delete_length;
        }
    }
    if (r == LITRYN_OK)
    {
        p->bytes[p->length] = 0;
        r = litryn_source_projection_create(s->allocator, p->bytes, p->length,
                                            litryn_source_revision(source) + 1,
                                            LITRYN_EDITOR_PROJECTION_BYTES, &p->projection);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_difference(s->projection, p->projection, &p->patch);
    }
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
        litryn_source_projection_destroy(s->projection);
        litryn_deallocate(s->allocator, s->bytes, s->length + 1, 1);
        s->patch = p->patch;
        s->projection = p->projection;
        s->bytes = p->bytes;
        s->length = p->length;
        p->projection = NULL;
        p->bytes = NULL;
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
    if (length > policy->source_bytes || length == SIZE_MAX)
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
    *s = (litryn_editor_session){.allocator = allocator,
                                 .length = length,
                                 .source_limit = policy->source_bytes,
                                 .edit_limit = policy->edits};
    litryn_vector_init(&s->languages_key, allocator, 1, 1);
    litryn_vector_init(&s->languages, allocator, 1, 1);
    r = litryn_source_projection_create(allocator, bytes, length, 1, LITRYN_EDITOR_PROJECTION_BYTES,
                                        &s->projection);
    if (r == LITRYN_OK)
    {
        s->eol = litryn_source_projection_get(s->projection).first_eol;
        memory = NULL;
        r = litryn_allocate(allocator, length + 1, 1, &memory);
        s->bytes = memory;
    }
    if (r == LITRYN_OK)
    {
        if (length)
        {
            memcpy(s->bytes, bytes, length);
        }
        s->bytes[length] = 0;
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
        if (r == LITRYN_OK)
        {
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
    size_t first = 0, second = 0;
    bool known = false;
    for (size_t at = 0; r == LITRYN_OK && at + n <= s->length; ++at)
    {
        const unsigned char *found = memchr(s->bytes + at, 'l', s->length - n + 1 - at);
        if (!found)
        {
            break;
        }
        at = (size_t)(found - s->bytes);
        if (memcmp(found, word, n))
        {
            continue;
        }
        const size_t start = at + n;
        if (!known || start > first)
        {
            const unsigned char *line = memchr(s->bytes + start, '\n', s->length - start);
            first = line ? (size_t)(line - s->bytes) : s->length;
            line = first < s->length ? memchr(s->bytes + first + 1, '\n', s->length - first - 1)
                                     : NULL;
            second = line ? (size_t)(line - s->bytes) : s->length;
            known = true;
        }
        const size_t end = second < s->length ? second + 1 : s->length;
        const size_t from = at > covered ? at : covered;
        if (end > from)
        {
            const size_t place[2] = {from, end - from};
            r = litryn_vector_append(key, place, sizeof(place));
            r = r == LITRYN_OK ? litryn_vector_append(key, s->bytes + from, end - from) : r;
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
    checkpoint_clear(s, &s->pending_export);
    checkpoint_clear(s, &s->saved);
    checkpoint_clear(s, &s->exported);
    litryn_live_destroy(s->live);
    litryn_vector_destroy(&s->languages_key);
    litryn_vector_destroy(&s->languages);
    litryn_vector_destroy(&s->licensed);
    litryn_source_history_destroy(s->history);
    litryn_source_projection_destroy(s->projection);
    litryn_deallocate(s->allocator, s->bytes, s->length + 1, 1);
    for (size_t i = 0; i < s->ack_count; ++i)
    {
        litryn_vector_destroy(&s->acknowledgements[i].signature);
    }
    litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_editor_session));
}

static litryn_result number(litryn_vector *v, litryn_u64 n);

/* A name in a command's record: its length, then its bytes, however long; NULL as "". */
static litryn_result name_record(litryn_vector *v, const char *name)
{
    const size_t length = name ? strlen(name) : 0;
    litryn_result r = number(v, length);
    return r == LITRYN_OK && length ? litryn_vector_append(v, name, length) : r;
}

/* The bytes name_record takes. */
static size_t name_record_bytes(const char *name)
{
    return 8 + (name ? strlen(name) : 0);
}

/* A command's text whole as a NUL-ended name, appended to *name, which the caller initialized. */
static litryn_result text_name(litryn_spelling *name, const litryn_editor_command *c)
{
    return c->length && memchr(c->text, 0, c->length)
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : litryn_spelling_append(name, c->text, c->length);
}

/* Room for an edit's bytes in *room, which the caller initialized: `fixed` bytes beside the
 * `names` bytes of the names it spells, however long (DEVELOPMENT "No artificial limits"). */
static litryn_result edit_room(litryn_spelling *room, size_t names, size_t fixed, char **bytes,
                               size_t *capacity)
{
    if (names > SIZE_MAX / 4 - fixed)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *capacity = names + fixed;
    return litryn_spelling_extend(room, *capacity, bytes);
}

static litryn_result number(litryn_vector *v, litryn_u64 n)
{
    unsigned char bytes[8];
    for (size_t i = 0; i < 8; ++i)
    {
        bytes[i] = (unsigned char)(n & 255);
        n >>= 8;
    }
    return litryn_vector_append(v, bytes, sizeof(bytes));
}

static litryn_result signature(litryn_editor_session *s, const litryn_editor_command *c,
                               litryn_vector *out)
{
    if (!c->sequence || !c->revision || c->kind < LITRYN_EDITOR_SOURCE_EDIT ||
        c->kind > LITRYN_EDITOR_TEXT_OBJECT_SET || (c->count && !c->changes) ||
        (c->length && !c->text) || (c->kind == LITRYN_EDITOR_PAGE_TREE) != (c->tree != NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->count > s->edit_limit || c->length > s->source_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if ((c->kind != LITRYN_EDITOR_SOURCE_EDIT && c->count) ||
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT && c->kind != LITRYN_EDITOR_REPLACE_DOCUMENT &&
         c->kind != LITRYN_EDITOR_SET_LANGUAGE && c->kind != LITRYN_EDITOR_FRAME_GEOMETRY &&
         c->kind != LITRYN_EDITOR_FRAME_THREAD && c->kind != LITRYN_EDITOR_STORY_COMPOSITION &&
         c->kind != LITRYN_EDITOR_STORY_STYLE && c->kind != LITRYN_EDITOR_STYLE_PARAGRAPH &&
         c->kind != LITRYN_EDITOR_OWNER_DECORATIONS && c->kind != LITRYN_EDITOR_IMAGE &&
         c->kind != LITRYN_EDITOR_PAGE_CREATE && c->kind != LITRYN_EDITOR_FRAME_PROPERTIES &&
         c->kind != LITRYN_EDITOR_FLOW_SET && c->kind != LITRYN_EDITOR_FRAME_FIT &&
         c->kind != LITRYN_EDITOR_LABEL_RENAME && c->kind != LITRYN_EDITOR_FIGURE_SET &&
         c->kind != LITRYN_EDITOR_DOCUMENT_IDENTITY && c->kind != LITRYN_EDITOR_PAGE_NUMBERING &&
         c->kind != LITRYN_EDITOR_COUNTER_STYLE && c->kind != LITRYN_EDITOR_GRAPHIC_PAINT &&
         c->kind != LITRYN_EDITOR_GRAPHIC_LINE && c->kind != LITRYN_EDITOR_BOX_EDIT &&
         c->kind != LITRYN_EDITOR_DECORATION_FIELD && c->kind != LITRYN_EDITOR_VALUE_SET &&
         c->kind != LITRYN_EDITOR_VALUE_FIX && c->kind != LITRYN_EDITOR_FONT_ADD &&
         c->kind != LITRYN_EDITOR_USE_INPUT && c->kind != LITRYN_EDITOR_USE_PLACE &&
         c->kind != LITRYN_EDITOR_FREE_MOVE && c->kind != LITRYN_EDITOR_TEXT_OBJECT_SET &&
         c->kind != LITRYN_EDITOR_PARAGRAPH_FIELDS && c->kind != LITRYN_EDITOR_STYLE_COMPOSITION &&
         c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_REPLACE_DOCUMENT && c->from > LITRYN_ERROR_REVISION_MISMATCH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Only a source edit, inserted text or a deletion is typed (EDITOR_APP "Typing and Undo"). */
    if (c->typing && c->kind != LITRYN_EDITOR_SOURCE_EDIT &&
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_GEOMETRY || c->kind == LITRYN_EDITOR_FRAME_THREAD ||
         c->kind == LITRYN_EDITOR_STORY_COMPOSITION || c->kind == LITRYN_EDITOR_STORY_STYLE ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_OWNER_DECORATIONS ||
         c->kind == LITRYN_EDITOR_PAGE_CREATE || c->kind == LITRYN_EDITOR_FRAME_PROPERTIES ||
         c->kind == LITRYN_EDITOR_FRAME_FIT || c->kind == LITRYN_EDITOR_LABEL_RENAME ||
         c->kind == LITRYN_EDITOR_FLOW_SET) &&
        (!c->length || memchr(c->text, 0, c->length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT &&
        (!c->style[0] || !c->input[0] || (c->length && memchr(c->text, 0, c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_USE_PLACE &&
        (!c->style[0] || !c->input[0] || (c->length && ((const char *)c->text)[c->length - 1])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE) &&
        (!c->format_visual || !c->style[0]))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION && !c->format_visual)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        const bool set = c->furniture_field == LITRYN_LIVE_PARAGRAPH_SET;
        /* A style named: a new style's, or the first line's style set. */
        const bool named = c->furniture_field == LITRYN_LIVE_PARAGRAPH_NEW_STYLE ||
                           (set && c->frame_fields == 2 && !c->paragraph_inherit &&
                            c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE);
        if (!c->format_visual || c->furniture_field > LITRYN_LIVE_PARAGRAPH_NO_STYLE ||
            (set ? c->frame_fields < 1 || c->frame_fields > 8 : c->frame_fields) ||
            (c->frame_fields >= 7 && (c->frame_columns || !c->length)) ||
            (c->frame_fields == 3 ? c->frame_columns > 9 || (c->length && !c->text) ||
                                        (c->length && memchr(c->text, 0, c->length))
             /* A `protrusion-amounts` list's entries are words and bytes, NULs among them. */
             : c->frame_fields == 8 ? !c->text
             : c->frame_fields >= 4
                 ? c->frame_columns > (c->frame_fields == 6 ? 4u : 3u) || (c->length && !c->text) ||
                       (c->length && memchr(c->text, 0, c->length))
                 : c->length != 0) ||
            (c->frame_fields == 1 && (c->property.length && !c->property.text)) ||
            named != (c->style[0] != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY &&
        (!c->style[0] || (c->property.length && !c->property.text)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->frame_count && (!c->frame_order || c->kind != LITRYN_EDITOR_FRAME_THREAD)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < c->frame_count; ++i)
    {
        if (!c->frame_order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->page_count && (!c->page_order || c->kind != LITRYN_EDITOR_PAGE_ORDER))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->page_count > LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < c->page_count; ++i)
    {
        if (!c->page_order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO) !=
        (c->frame_create != NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->layer_count && (c->kind != LITRYN_EDITOR_NON_PRINTING || !c->layers)) ||
        c->layer_count > SIZE_MAX / 16)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        if (c->decoration_count && !c->decorations)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < c->decoration_count; ++i)
        {
            if (!c->decorations[i] || !c->decorations[i][0])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if ((c->kind == LITRYN_EDITOR_GRAPHIC) != (c->graphic != NULL) ||
        (c->graphic && (c->graphic_operation > LITRYN_PUBLISHING_GRAPHIC_UPDATE ||
                        c->graphic_operation < LITRYN_PUBLISHING_GRAPHIC_CREATE ||
                        !c->graphic->id || !c->graphic->page_id)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_IMAGE) != (c->image != NULL) ||
        (c->image && (c->image_operation > LITRYN_PUBLISHING_IMAGE_FIT ||
                      c->image_operation < LITRYN_PUBLISHING_IMAGE_CREATE || !c->image->id ||
                      !c->image->page_id ||
                      (c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE && c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool fielded =
        c->kind == LITRYN_EDITOR_COMPOSITION_RECORD || c->kind == LITRYN_EDITOR_STYLE_CREATE;
    if ((c->kind == LITRYN_EDITOR_STYLE_CREATE) != (c->style_values != NULL) ||
        (!fielded && c->composition_count) ||
        c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT ||
        (c->composition_count && (!c->composition_fields || !c->composition_values)) ||
        (c->style_values && (c->style_values->language_length > SIZE_MAX / 4 ||
                             (c->style_values->language_length && !c->style_values->language))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t size =
        216 +
        (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY ? 8 + 48 * LITRYN_PUBLISHING_FRAME_LENGTHS : 0);
    if (fielded)
    {
        size += 8 + 16 * c->composition_count;
    }
    if (c->style_values)
    {
        size += 136 + c->style_values->language_length;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_PROPERTIES || c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        size += 32;
    }
    if (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY || c->kind == LITRYN_EDITOR_PAGE_NUMBERING)
    {
        size += 8;
    }
    if (c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
        c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
        c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_CREATE ||
        c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
        c->kind == LITRYN_EDITOR_PAGE_NUMBERING || c->kind == LITRYN_EDITOR_GRAPHIC_PAINT ||
        c->kind == LITRYN_EDITOR_GRAPHIC_LINE || c->kind == LITRYN_EDITOR_BOX_EDIT ||
        c->kind == LITRYN_EDITOR_DECORATION_FIELD || c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        size += name_record_bytes(c->style);
    }
    if (c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT || c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        size += name_record_bytes(c->style) + name_record_bytes(c->input);
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        size += 72;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
        c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION)
    {
        size += 8;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        size += 80 + c->property.length;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        size += 8 * 15 + name_record_bytes(c->style) + c->property.length;
    }
    if (c->frame_create)
    {
        size += name_record_bytes(c->frame_create->id) + name_record_bytes(c->frame_create->page) +
                name_record_bytes(c->frame_create->story) +
                name_record_bytes(c->frame_create->after) + 48 * LITRYN_PUBLISHING_FRAME_LENGTHS +
                16;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        size += 8;
        for (size_t i = 0; i < c->frame_count; ++i)
        {
            size += name_record_bytes(c->frame_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        size += 8;
        for (size_t i = 0; i < c->page_count; ++i)
        {
            size += name_record_bytes(c->page_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        size += 8 + 8 * c->layer_count;
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        size += 8;
        for (size_t i = 0; i < c->decoration_count; ++i)
        {
            size += name_record_bytes(c->decorations[i]);
        }
    }
    if (c->graphic)
    {
        size += 16 + 48 * 5 + 48;
    }
    if (c->image)
    {
        size += 16 + 32 + 48 * 4 + 24 * 4 + 32;
    }
    if (c->count > (SIZE_MAX - size) / 24 || c->length > SIZE_MAX - size - c->count * 24)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size += c->count * 24 + c->length;
    for (size_t i = 0; i < c->count; ++i)
    {
        if (c->changes[i].length && !c->changes[i].text)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A command of any size keeps its exact record (DEVELOPMENT "No artificial limits"); only
         * the store of past receipts is budgeted, below. */
        if (c->changes[i].length > SIZE_MAX - size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        size += c->changes[i].length;
    }
    litryn_vector v = {0};
    litryn_result r = litryn_vector_init(&v, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&v, size);
    }
    const litryn_u64 fields[] = {c->sequence,
                                 c->revision,
                                 (litryn_u64)c->kind,
                                 c->count,
                                 c->target.epoch,
                                 c->target.generation,
                                 c->target.revision,
                                 c->target.attempt,
                                 c->target.publication,
                                 c->target.evaluation,
                                 c->target.resources,
                                 c->target.target,
                                 c->target.anchor,
                                 c->target.focus,
                                 (litryn_u64)c->action,
                                 c->length,
                                 c->format_visual,
                                 c->from,
                                 c->to,
                                 (litryn_u64)c->wrapper,
                                 (litryn_u64)c->wrapper_state,
                                 c->snapshot,
                                 c->saved,
                                 c->composition_field,
                                 c->composition_value,
                                 (litryn_u64)c->composition_amount,
                                 c->compact_source,
                                 c->typing};
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        r = number(&v, fields[i]);
    }
    if (fielded && r == LITRYN_OK)
    {
        r = number(&v, c->composition_count);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->composition_count; ++i)
    {
        r = number(&v, (litryn_u64)c->composition_fields[i]);
        if (r == LITRYN_OK)
        {
            r = number(&v, (litryn_u64)c->composition_values[i]);
        }
    }
    if (c->style_values)
    {
        const litryn_publishing_style_values *style = c->style_values;
        const litryn_u64 parts[] = {style->written,
                                    style->size.absolute.numerator,
                                    style->size.absolute.denominator,
                                    style->leading.absolute.numerator,
                                    style->leading.absolute.denominator,
                                    style->space_before.absolute.numerator,
                                    style->space_before.absolute.denominator,
                                    style->space_after.absolute.numerator,
                                    style->space_after.absolute.denominator,
                                    style->weight,
                                    style->italic,
                                    style->break_before,
                                    style->keep_with_next,
                                    style->orphans,
                                    style->widows,
                                    style->language_length,
                                    (litryn_u64)style->size.absolute.negative |
                                        (litryn_u64)style->leading.absolute.negative << 1 |
                                        (litryn_u64)style->space_before.absolute.negative << 2 |
                                        (litryn_u64)style->space_after.absolute.negative << 3};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(*parts); ++i)
        {
            r = number(&v, parts[i]);
        }
        if (r == LITRYN_OK && style->language_length)
        {
            r = style->language ? litryn_vector_append(&v, style->language, style->language_length)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->image)
    {
        const litryn_publishing_image *image = c->image;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->id, strlen(image->id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->page_id, strlen(image->page_id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->digest, sizeof(image->digest));
        }
        const litryn_u64 parts[] = {c->image_operation, image->specified, c->image_fit,
                                    c->image_align};
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            r = number(&v, parts[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            const litryn_quantity_length q = c->image_window[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 3; ++j)
            {
                r = number(&v, values[j]);
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            const litryn_quantity_length q = image->lengths[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative,  q.em.numerator,
                                         q.em.denominator,     q.em.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 6; ++j)
            {
                r = number(&v, values[j]);
            }
        }
    }
    if (c->graphic)
    {
        const litryn_publishing_graphic *g = c->graphic;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, g->id, strlen(g->id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, g->page_id, strlen(g->page_id) + 1);
        }
        const litryn_u64 parts[] = {c->graphic_operation, g->kind, g->rgb[0], g->rgb[1], g->rgb[2]};
        for (size_t i = 0; r == LITRYN_OK && i < 5; ++i)
        {
            r = number(&v, parts[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < 5; ++i)
        {
            const litryn_quantity_length q = g->lengths[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative,  q.em.numerator,
                                         q.em.denominator,     q.em.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 6; ++j)
            {
                r = number(&v, values[j]);
            }
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        r = number(&v, c->layer_count);
        for (size_t i = 0; r == LITRYN_OK && i < c->layer_count; ++i)
        {
            r = number(&v, c->layers[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        r = number(&v, c->decoration_count);
        for (size_t i = 0; r == LITRYN_OK && i < c->decoration_count; ++i)
        {
            r = name_record(&v, c->decorations[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PAGE_TREE)
    {
        const litryn_publishing_tree_request *tree = c->tree;
        const litryn_u64 parts[] = {tree->action,
                                    tree->count,
                                    tree->dx.absolute.numerator,
                                    tree->dx.absolute.denominator,
                                    tree->dx.absolute.negative,
                                    tree->dy.absolute.numerator,
                                    tree->dy.absolute.denominator,
                                    tree->dy.absolute.negative,
                                    tree->field,
                                    tree->clear,
                                    tree->ratio[0].numerator,
                                    tree->ratio[0].denominator,
                                    tree->ratio[0].negative,
                                    tree->ratio[1].numerator,
                                    tree->ratio[1].denominator,
                                    tree->ratio[1].negative,
                                    tree->width.absolute.numerator,
                                    tree->width.absolute.denominator,
                                    tree->height.absolute.numerator,
                                    tree->height.absolute.denominator,
                                    tree->specified,
                                    tree->rgb[0],
                                    tree->rgb[1],
                                    tree->rgb[2]};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
        const char *const names[] = {tree->target, tree->before, tree->name};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = name_record(&v, names[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < tree->count; ++i)
        {
            r = name_record(&v, tree->ids[i]);
        }
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY || c->kind == LITRYN_EDITOR_PAGE_NUMBERING ||
         c->kind == LITRYN_EDITOR_GRAPHIC_LINE || c->kind == LITRYN_EDITOR_BOX_EDIT))
    {
        r = number(&v, c->furniture_field);
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns, c->paragraph_choice};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns, c->paragraph_choice};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        r = number(&v, c->frame_columns);
        if (r == LITRYN_OK)
        {
            r = number(&v, c->furniture_field);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FRAME_PROPERTIES)
    {
        r = number(&v, c->frame_columns);
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_balance);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns,
                                    c->furniture_length.absolute.numerator,
                                    c->furniture_length.absolute.denominator};
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (c->frame_create)
    {
        const char *const ids[] = {c->frame_create->id, c->frame_create->page,
                                   c->frame_create->story, c->frame_create->after};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            r = name_record(&v, ids[i]);
        }
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_create->columns | (litryn_u64)c->frame_create->unit << 8);
        }
    }
    if (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY || c->frame_create)
    {
        if (r == LITRYN_OK && !c->frame_create)
        {
            r = number(&v, c->frame_fields);
        }
        for (size_t field = 0; r == LITRYN_OK && field < LITRYN_PUBLISHING_FRAME_LENGTHS; ++field)
        {
            const litryn_quantity_length value =
                c->frame_create ? c->frame_create->lengths[field] : c->frame_lengths[field];
            const litryn_u64 parts[] = {value.absolute.numerator, value.absolute.denominator,
                                        value.absolute.negative,  value.em.numerator,
                                        value.em.denominator,     value.em.negative};
            for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
            {
                r = number(&v, parts[i]);
            }
        }
    }
    if (r == LITRYN_OK && (c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
                           c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION))
    {
        r = number(&v, c->composition_inherit);
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        const litryn_quantity_length value = c->property.size;
        const litryn_u64 parts[] = {(litryn_u64)c->property.field,
                                    c->property.inherit,
                                    c->property.boolean,
                                    value.absolute.numerator,
                                    value.absolute.denominator,
                                    value.absolute.negative,
                                    value.em.numerator,
                                    value.em.denominator,
                                    value.em.negative,
                                    c->property.length,
                                    c->property.unit};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, c->property.text, c->property.length);
        }
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        const litryn_quantity_length value = c->paragraph_length;
        const litryn_u64 parts[] = {(litryn_u64)c->paragraph_field,
                                    c->paragraph_inherit,
                                    c->paragraph_choice,
                                    value.absolute.numerator,
                                    value.absolute.denominator,
                                    value.absolute.negative,
                                    value.em.numerator,
                                    value.em.denominator,
                                    value.em.negative};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        const litryn_quantity_length type = c->property.size;
        const litryn_quantity_length length = c->paragraph_length;
        const litryn_u64 parts[] = {c->furniture_field,        c->frame_fields,
                                    c->frame_columns,          (litryn_u64)c->property.field,
                                    c->property.inherit,       c->property.boolean,
                                    type.absolute.numerator,   type.absolute.denominator,
                                    c->property.length,        (litryn_u64)c->paragraph_field,
                                    c->paragraph_inherit,      c->paragraph_choice,
                                    length.absolute.numerator, length.absolute.denominator,
                                    length.absolute.negative,  c->property.unit};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, c->property.text, c->property.length);
        }
        if (r == LITRYN_OK)
        {
            r = name_record(&v, c->style);
        }
    }
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_count);
        }
        for (size_t i = 0; r == LITRYN_OK && i < c->frame_count; ++i)
        {
            r = name_record(&v, c->frame_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        if (r == LITRYN_OK)
        {
            r = number(&v, c->page_count);
        }
        for (size_t i = 0; r == LITRYN_OK && i < c->page_count; ++i)
        {
            r = name_record(&v, c->page_order[i]);
        }
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
         c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_CREATE ||
         c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
         c->kind == LITRYN_EDITOR_PAGE_NUMBERING || c->kind == LITRYN_EDITOR_GRAPHIC_PAINT ||
         c->kind == LITRYN_EDITOR_GRAPHIC_LINE || c->kind == LITRYN_EDITOR_BOX_EDIT ||
         c->kind == LITRYN_EDITOR_DECORATION_FIELD || c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH ||
         c->kind == LITRYN_EDITOR_COUNTER_STYLE))
    {
        r = name_record(&v, c->style);
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_USE_INPUT || c->kind == LITRYN_EDITOR_USE_PLACE))
    {
        r = name_record(&v, c->style);
        if (r == LITRYN_OK)
        {
            r = name_record(&v, c->input);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&v, c->text, c->length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->count; ++i)
    {
        const litryn_editor_source_change *change = c->changes + i;
        r = number(&v, change->from);
        if (r == LITRYN_OK)
        {
            r = number(&v, change->to);
        }
        if (r == LITRYN_OK)
        {
            r = number(&v, change->length);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, change->text, change->length);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_publishing(litryn_editor_session *s, litryn_u64 revision,
                                               litryn_publishing_report *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_result r = litryn_live_frontend_prepare(s->live);
    litryn_authored_source_entry entry;
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    return r == LITRYN_OK ? litryn_live_publishing(s->live, entry.id, out) : r;
}

/* A table's cells joined as one checked edit and one Undo step (LANGUAGE §8): the cells of the
 * source range's first and last characters, and every cell between them in the table's grid. */
static litryn_result table_join_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
    size_t from = 0;
    size_t to = 0;
    litryn_authored_source_entry entry;
    litryn_result r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &from);
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_byte(s->projection, c->revision, c->to, &to);
    }
    if (r == LITRYN_OK && from > to)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_frontend_prepare(s->live);
    }
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector bytes;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The last character's cell, not the one its end touches. */
    r = litryn_table_join_plan(s->allocator, litryn_live_source(s->live), entry.id, c->revision,
                               authored, from, to > from ? to - 1 : to, c->compact_source, &bytes,
                               &edit);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* One page-geometry field of a \paginate, written as a checked edit; an invalid value
 * leaves the source unchanged, a refused paper with its problem in *problem. */
static litryn_result flow_set_command(litryn_editor_session *s, const litryn_editor_command *c,
                                      litryn_live_update *out, unsigned *problem)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? text_name(&id, c) : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, c->length, 640, &bytes, &capacity) : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_sequence_set(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, id.bytes,
            c->furniture_field, c->furniture_length, c->frame_columns, bytes, capacity, &edit);
        if (r != LITRYN_OK && c->furniture_field == LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6)
        {
            *problem = litryn_publishing_paper_problem(report.result, litryn_live_source(s->live),
                                                       c->revision, id.bytes);
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* One field of the document's identity into \\document: one source edit, one Undo step. */
static litryn_result document_identity_command(litryn_editor_session *s,
                                               const litryn_editor_command *c,
                                               litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value however long, with its field's name: at worst three bytes a byte, a
     * list of one-byte keywords each quoted and separated (`"a", `). */
    char *bytes = NULL;
    size_t capacity = 0;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = c->length > (SIZE_MAX - 256) / 3 ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
        capacity = 3 * c->length + 256;
        r = r == LITRYN_OK ? litryn_allocate(s->allocator, capacity, 1, (void **)&bytes) : r;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_identity(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->furniture_field, (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, capacity, 1);
    }
    return r;
}

static litryn_result proposal_resolves(litryn_editor_session *, const litryn_source_edit *, bool *,
                                       unsigned *);
static litryn_result proposal_edits_resolve(litryn_editor_session *, const litryn_source_edit *,
                                            size_t, bool *, unsigned *);

/* One language's hyphenation exceptions (furniture_field 9; text the tag, NUL, then the words
 * as typed) written into \\document's record (litryn_exceptions_plan), or a \\document declared
 * with them: one source edit, one Undo step. A list the graph refuses names its problem (3260). */
static litryn_result exceptions_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_editor_receipt *receipt)
{
    const char *text = (const char *)c->text;
    const char *gap = c->length ? memchr(text, 0, c->length) : NULL;
    if (!gap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t tag = (size_t)(gap - text);
    litryn_vector bytes;
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    litryn_source_edit edit = {0};
    bool declare = false;
    const litryn_source *source = litryn_live_source(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_live_frontend_prepare(s->live);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(litryn_live_authored(s->live), 0, &entry);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_exceptions_plan(s->allocator, source, entry.id, c->revision,
                                   litryn_live_authored(s->live), text, tag, gap + 1,
                                   c->length - tag - 1, &bytes, &edit, &declare);
    }
    /* No \\document: one declared, placed as the identity's are. */
    char *declared = NULL;
    const size_t capacity = bytes.length + 8;
    if (r == LITRYN_OK && declare)
    {
        r = litryn_allocate(s->allocator, capacity, 1, (void **)&declared);
    }
    if (r == LITRYN_OK && declare)
    {
        litryn_publishing_report report = {0};
        litryn_publishing_view view;
        r = litryn_editor_session_publishing(s, c->revision, &report);
        r = r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
        r = r == LITRYN_OK ? litryn_publishing_get(report.result, &view) : r;
        if (r == LITRYN_OK)
        {
            r = litryn_publishing_document_identity(report.result, source, view.source_id,
                                                    c->revision, 9, bytes.data, bytes.length,
                                                    declared, capacity, &edit);
        }
        litryn_publishing_report_destroy(&report);
    }
    const bool changes = edit.delete_length || edit.insert_length;
    if (r == LITRYN_OK && changes)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = proposal_resolves(s, &edit, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && changes)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1,
                                         &receipt->update);
    }
    if (declared)
    {
        litryn_deallocate(s->allocator, declared, capacity, 1);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Which document layers are non-printing, written into \\document: one source edit, one Undo
 * step. */
static litryn_result non_printing_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each layer's name and its separator. */
    size_t names = 0;
    for (size_t k = 0; r == LITRYN_OK && k < view.document_layer_count; ++k)
    {
        names += strlen(view.document_layers[k]) + 2;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, names, 32, &bytes, &capacity) : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_non_printing(report.result, litryn_live_source(s->live),
                                                    view.source_id, c->revision, c->layers,
                                                    c->layer_count, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A page producer's `numbering:` or `start:`: one source edit, one Undo step. */
static litryn_result page_numbering_command(litryn_editor_session *s,
                                            const litryn_editor_command *c, litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value, each byte written at most twice (escaped), however long. */
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r != LITRYN_OK             ? r
        : c->length > SIZE_MAX / 4 ? LITRYN_ERROR_OVERFLOW
                                   : edit_room(&room, 2 * c->length, 256, &bytes, &capacity);
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_page_numbering(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field, (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A running head or the page count at the end of an artwork frame's text: one source edit, one
 * Undo step. */
static litryn_result decoration_field_command(litryn_editor_session *s,
                                              const litryn_editor_command *c,
                                              litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_spelling frame, room;
    litryn_spelling_init(&frame, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? text_name(&frame, c) : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, c->length, 96, &bytes, &capacity) : r;
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_decoration_field(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            frame.bytes, c->furniture_field, c->frame_columns, c->composition_value,
            c->paragraph_choice, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&frame);
    return r;
}

/* A counter option (numbering, reset-at, mark-style, label-style) of a numbered kind, in its `for:`
 * style: one source edit, one Undo step. */
static litryn_result counter_style_command(litryn_editor_session *s, const litryn_editor_command *c,
                                           litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value, each byte written at most twice (escaped), and a figure's kind, however
     * long. */
    const size_t kind = c->style ? strlen(c->style) : 0;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r != LITRYN_OK ? r
        : c->length > SIZE_MAX / 4 || kind > SIZE_MAX / 4
            ? LITRYN_ERROR_OVERFLOW
            : edit_room(&room, 2 * c->length + kind, 512, &bytes, &capacity);
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_counter_style(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->furniture_field, c->frame_columns, c->style, c->paragraph_choice,
            (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A graphic's colour from a swatch: one source edit, one Undo step. */
static litryn_result graphic_paint_command(litryn_editor_session *s, const litryn_editor_command *c,
                                           litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling color, room;
    litryn_spelling_init(&color, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? text_name(&color, c) : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, c->length, 64, &bytes, &capacity) : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                            view.source_id, c->revision, c->style, color.bytes,
                                            bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&color);
    return r;
}

/* One part of a graphic's stroke (LANGUAGE §5): one transaction, one Undo step. */
static litryn_result graphic_line_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The value, a line's or a paint's name among them, whole; an edge's names are written as
     * many as four times. */
    litryn_spelling value, room;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? text_name(&value, c) : r;
    r = r == LITRYN_OK && c->length > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, 4 * c->length, 160, &bytes, &capacity) : r;
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK && c->furniture_field == 8)
    {
        /* Its overprint (LANGUAGE §5): none, fill, stroke or both. */
        r = litryn_publishing_graphic_overprint(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, c->style, value.bytes,
                                                bytes, capacity, plan.edits);
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 10 && c->furniture_field <= 12)
    {
        /* Its text wrap (LANGUAGE §5): `wrap:`, `wrap-gap:` in points, or `wrap-side:`. */
        r = litryn_publishing_graphic_wrap(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 10, value.bytes, bytes, capacity, plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK && c->furniture_field == 9)
    {
        /* Its paint as CMYK: four shares in percent, `80 10 0 20`, written as a record. */
        char share[4][8] = {{0}};
        char record[64];
        const int words =
            sscanf(value.bytes, "%7s %7s %7s %7s", share[0], share[1], share[2], share[3]);
        const int n = snprintf(record, sizeof(record), "(c: %s%%, m: %s%%, y: %s%%, k: %s%%)",
                               share[0], share[1], share[2], share[3]);
        r = words == 4 && n > 0 && (size_t)n < sizeof(record)
                ? litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, c->style, record,
                                                  bytes, capacity, plan.edits)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_line(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field, value.bytes, bytes, capacity, &plan, c->compact_source);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&value);
    return r;
}

/* The problem a refused fill names when it names no paint (field 0, a box's or a paragraph's
 * fill), or zero. */
static unsigned fill_problem(const litryn_publishing *p, bool fill, const char *value)
{
    return fill && p && !litryn_publishing_paint_named(p, value)
               ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAINT_NAME
               : 0;
}

/* One option of a box's own paint or corners (LANGUAGE §5): one transaction, one Undo step; a
 * fill naming no paint is refused with its problem in *problem. */
static litryn_result box_edit_command(litryn_editor_session *s, const litryn_editor_command *c,
                                      litryn_live_update *out, unsigned *problem)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling value, room;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? text_name(&value, c) : r;
    /* A stroke written out by edge holds its line four times. */
    r = r == LITRYN_OK && c->length > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, 4 * c->length, 1024, &bytes, &capacity) : r;
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK && (c->furniture_field == 30 || c->furniture_field == 31))
    {
        /* A frame's vertical-align or first-baseline. */
        r = litryn_publishing_frame_text_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 30, value.bytes, bytes, capacity, &plan, c->compact_source);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 13 && c->furniture_field <= 15)
    {
        /* A path frame's side, alignment or effect. */
        r = litryn_publishing_frame_path_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 13, value.bytes, bytes, capacity, plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK && c->furniture_field == 12)
    {
        /* A frame's shape (LANGUAGE §5): rectangle, ellipse or a declared outline's name. */
        r = litryn_publishing_frame_shape(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, c->style, value.bytes, bytes,
                                          capacity, plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_box_edit(report.result, litryn_live_source(s->live), view.source_id,
                                       c->revision, c->style, c->furniture_field, value.bytes,
                                       bytes, capacity, &plan, c->compact_source);
        if (r != LITRYN_OK)
        {
            *problem = fill_problem(report.result, c->furniture_field == 0, value.bytes);
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&value);
    return r;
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
static litryn_result apply_with_files(litryn_editor_session *s, litryn_u64 revision,
                                      const litryn_source_edit *own, size_t own_count,
                                      const litryn_source_edit *others, const litryn_u32 *entries,
                                      size_t count, bool planned, litryn_live_update *out)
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

/* Rename one label and all its references: one transaction, one Undo step. */
static litryn_result label_rename_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    if (c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (c->length && memchr(c->text, 0, c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The new name, NUL-ended, however long. */
    litryn_vector name;
    litryn_result r = litryn_vector_init(&name, s->allocator, 1, 1);
    if (r == LITRYN_OK && c->length)
    {
        r = litryn_vector_append(&name, c->text, c->length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&name, "", 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&name);
        return r;
    }
    const char *to = name.data;
    r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector edits = {0};
    litryn_vector entries = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&entries, s->allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_rename_plan(litryn_live_source(s->live), entry.id, authored, c->style,
                                        to, &edits, &entries);
    }
    /* In a book the declaration is this file's (book_target_elsewhere) and its references in
     * the other files follow it in the same transaction: the edits come grouped by file. */
    const litryn_source_edit *all = edits.data;
    const litryn_u32 *files = entries.data;
    size_t own = 0;
    while (r == LITRYN_OK && own < edits.length && !files[own])
    {
        ++own;
    }
    if (r == LITRYN_OK)
    {
        r = apply_with_files(s, c->revision, all, own, all + own, files + own, edits.length - own,
                             false, out);
    }
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&edits);
    litryn_vector_destroy(&name);
    return r;
}

/* One checked figure field. The ordinal counts figures in logical order at this
 * exact revision. A first label refuses a name already declared or referenced. */
static litryn_result figure_set_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
    /* The new id, NUL-ended, and then the edit's insert: any length. */
    litryn_vector bytes;
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_publishing_report report = {0};
    r = litryn_editor_session_publishing(s, c->revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_semantic_entry *figure = NULL;
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
        const litryn_semantic_index *x = litryn_publishing_semantics(report.result);
        const litryn_semantic_entry *entries = x->entries.data;
        size_t ordinal = 0;
        for (size_t i = 0; r == LITRYN_OK && !figure && i < x->entries.length; ++i)
        {
            if (entries[i].kind == LITRYN_SEMANTIC_FIGURE && ordinal++ == c->frame_columns)
            {
                figure = &entries[i];
            }
        }
        /* Another file of the book's figure is edited there. */
        if (r == LITRYN_OK && (!figure || figure->origin.source_entry ||
                               c->furniture_field > LITRYN_SEMANTIC_FIGURE_SPAN))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && c->furniture_field == LITRYN_SEMANTIC_FIGURE_ID)
        {
            if (c->length) /* No text may come as no pointer. */
            {
                r = litryn_vector_append(&bytes, c->text, c->length);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&bytes, "", 1);
            }
            if (r == LITRYN_OK)
            {
                const char *name = bytes.data;
                const litryn_semantic_reference *refs = x->references.data;
                bool taken = litryn_semantic_find_label(x, name) != NULL;
                for (size_t i = 0; !taken && i < x->references.length; ++i)
                {
                    taken = !refs[i].url && !strcmp(refs[i].label, name);
                }
                r = taken ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
            }
        }
    }
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_figure_plan(
            litryn_live_source(s->live), view.source_id, litryn_live_authored(s->live), figure,
            (litryn_semantic_figure_field)c->furniture_field, c->text, c->length, &bytes, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, edit.delete_length || edit.insert_length ? 1 : 0,
                                         out);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

static bool composition_admits(const litryn_composition_resolution *now,
                               litryn_composition_field field, long value, bool inherit);

/* The style a text owner's top scope resolves its composition through: its wrapping \\block's
 * subject, else its own `text-style:` (LANGUAGE §6); NULL for neither. */
static const char *scope_style(const litryn_publishing_story *t)
{
    return t->wrapper_style[0] ? t->wrapper_style : t->text_style[0] ? t->text_style : NULL;
}

/* A declared text owner's starting composition (LANGUAGE §6): its wrapping \\block's style
 * and own options over the story's and the document's, as a paragraph at the top of its text
 * resolves it; *out_story is its index. A frame's own text and another file's are refused, as
 * the story style's planner refuses them. */
static litryn_result story_composition_resolve(litryn_editor_session *s,
                                               const litryn_publishing *graph,
                                               const litryn_publishing_view *view, const char *id,
                                               size_t *out_story,
                                               litryn_composition_resolution *out)
{
    size_t story = SIZE_MAX;
    for (size_t i = 0; i < view->source_story_count; ++i)
    {
        if (!strcmp(view->stories[i].id, id))
        {
            story = i;
        }
    }
    if (story == SIZE_MAX || view->stories[story].own || view->stories[story].text.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_story *t = &view->stories[story];
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    *out_story = story;
    return litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live),
                                            view->source_id, litryn_live_authored(s->live), &budget,
                                            graph, story, scope_style(t), t->text_wrapper, out);
}

/* One composition field of a text owner's text (LANGUAGE §6): written among the options of
 * the \\block wrapping all of it, or a new `\\block(field:value){…}` round the text; a reset
 * removes the field, and the wrapper with it when nothing else remains. A value the text already
 * resolves, or a reset of a field the wrapper does not set, changes nothing. */
static litryn_result story_composition_command(litryn_editor_session *s,
                                               const litryn_editor_command *c,
                                               litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? text_name(&id, c) : r;
    size_t story = SIZE_MAX;
    litryn_composition_resolution now;
    if (r == LITRYN_OK)
    {
        r = story_composition_resolve(s, report.result, &view, id.bytes, &story, &now);
    }
    if (r == LITRYN_OK && (now.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                           !composition_admits(&now, c->composition_field, c->composition_amount,
                                               c->composition_inherit)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    const litryn_publishing_story *t = r == LITRYN_OK ? &view.stories[story] : NULL;
    const bool local = t && now.scopes[c->composition_field] == LITRYN_COMPOSITION_LOCAL_SCOPE;
    /* Nothing to do: a reset of an inherited field, or a value the text resolves already. */
    const bool same =
        t && !local &&
        (c->composition_inherit ||
         litryn_composition_value(&now.spec, c->composition_field) == c->composition_amount);
    if (r == LITRYN_OK && !same && litryn_authored_handle_is_valid(t->text_wrapper))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_scope_plan(
            s->allocator, litryn_live_source(s->live), view.source_id,
            litryn_live_authored(s->live), c->revision, t->text_wrapper, c->composition_field,
            c->composition_amount, c->composition_inherit, bytes, sizeof(bytes), &plan);
        /* The wrapper's last option gone, the wrapper goes too: its `\\block(…){` and `}`. */
        const bool bare = r == LITRYN_OK && plan.count == 1 &&
                          plan.edits[0].start == t->text_options.start &&
                          plan.edits[0].delete_length == t->text_options.length &&
                          !plan.edits[0].insert_length && !t->wrapper_style[0];
        if (bare)
        {
            edits[0] =
                (litryn_source_edit){.start = t->text_block.start,
                                     .delete_length = t->text_body.start + 1 - t->text_block.start};
            edits[1] = (litryn_source_edit){.start = t->text_body.start + t->text_body.length - 1,
                                            .delete_length = 1};
            count = 2;
        }
        else if (r == LITRYN_OK && plan.count <= 2)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
        else if (r == LITRYN_OK)
        {
            r = LITRYN_ERROR_LIMIT;
        }
    }
    else if (r == LITRYN_OK && !same)
    {
        /* `\\block(field:value){` after the text's `{`, its `}` before the text's own. */
        static const char prefix[] = "\\block";
        size_t length = 0;
        memcpy(bytes, prefix, sizeof(prefix) - 1);
        r = litryn_composition_field_record(c->composition_field, c->composition_amount,
                                            bytes + sizeof(prefix) - 1,
                                            sizeof(bytes) - sizeof(prefix) - 2, &length);
        if (r == LITRYN_OK)
        {
            length += sizeof(prefix) - 1;
            bytes[length] = '{';
            bytes[length + 1] = '}';
            edits[0] = (litryn_source_edit){.start = t->text.start + 1,
                                            .insert = (const unsigned char *)bytes,
                                            .insert_length = length + 1};
            edits[1] = (litryn_source_edit){.start = t->text.start + t->text.length - 1,
                                            .insert = (const unsigned char *)bytes + length + 1,
                                            .insert_length = 1};
            count = 2;
        }
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
    litryn_publishing_report_destroy(&report);
    litryn_spelling_destroy(&id);
    return r;
}

static litryn_result story_style_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? text_name(&id, c) : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, strlen(c->style), 48, &bytes, &capacity) : r;
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_story_style(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, id.bytes, c->style, bytes,
                                          capacity, edits, &count);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* Whether setting one composition field over a valid merged record keeps it valid: a range keeps
 * min <= desired <= max (LANGUAGE §6), so a part past another is refused before any edit. A
 * reset, or a record that is already refused, is left to its located diagnostic. */
static bool composition_admits(const litryn_composition_resolution *now,
                               litryn_composition_field field, long value, bool inherit)
{
    if (inherit || now->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return true;
    }
    litryn_composition_spec spec = now->spec;
    return litryn_composition_set(&spec, field, value) == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
           litryn_composition_validate(&spec) == LITRYN_DOCUMENT_CONFIG_RESOLVED;
}

/* What a new style with no `base:` has where it writes nothing (LANGUAGE §6): the document's
 * style, `\\document`'s own options and then the chain its `style:` names, over the engine's (the
 * session's baseline text, a paragraph's native defaults, litryn_composition_defaults). A value
 * that holds without context is `known`; one this reader cannot decide without its paragraph (a
 * length layout chooses, an expression naming more than numbers) is not, and a preset writes its
 * own value there. */
typedef struct style_inherited
{
    unsigned known; /* 1 << litryn_publishing_style_value */
    litryn_quantity_length size;
    unsigned char language[256];
    size_t language_length;
    unsigned weight;
    bool italic;
    litryn_publishing_paragraph paragraph;
    litryn_composition_resolution composition;
} style_inherited;

/* The value bound to text property `property` in a document style's own options (`call`), null
 * when they do not write it. */
static litryn_result written_property(const litryn_authored_result *authored,
                                      const litryn_source *source, litryn_source_id id,
                                      const litryn_publishing *graph, litryn_authored_handle call,
                                      litryn_presentation_property property,
                                      litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    const char *wanted = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)property);
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, call, &info);
    for (size_t i = 0; r == LITRYN_OK && i < info.entry_count; ++i)
    {
        litryn_authored_entry field;
        litryn_authored_node_info binding;
        r = litryn_authored_result_entry(authored, call, i, &field);
        r = r == LITRYN_OK ? litryn_authored_result_node(authored, field.target, &binding) : r;
        if (r != LITRYN_OK || field.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            binding.kind != LITRYN_AUTHORED_BINDING || !binding.entry_count ||
            litryn_publishing_omits(graph, field.target))
        {
            continue; /* The subject, or left out: as if not written. */
        }
        litryn_authored_name name;
        litryn_authored_origin spelled;
        char key[32] = {0};
        r = litryn_authored_result_name(authored, field.target, &name);
        r = r == LITRYN_OK ? litryn_authored_result_name_segment(authored, name, 0, &spelled) : r;
        if (r != LITRYN_OK || spelled.length >= sizeof(key))
        {
            continue;
        }
        r = litryn_authored_result_copy_origin(authored, &spelled, id, source, key);
        if (r == LITRYN_OK && !strcmp(key, wanted))
        {
            litryn_authored_entry value;
            r = litryn_authored_result_entry(authored, field.target, 0, &value);
            *out = r == LITRYN_OK ? value.target : *out;
            return r;
        }
    }
    return r;
}

/* One text property's value as a document style writes it, read as a library's style is
 * (litryn_library_style): a size (its em part kept), a language tag, a weight or italic as a
 * litryn_content_italic. *readable is false for a value that needs its context. */
static litryn_result written_text(litryn_editor_session *s, litryn_source_id id,
                                  const litryn_publishing *graph, litryn_authored_handle value,
                                  litryn_content_property *out, unsigned char *language,
                                  bool *readable)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    const litryn_source *source = litryn_live_source(s->live);
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(authored, value, &n);
    *readable = false;
    if (r != LITRYN_OK || n.issue_count)
    {
        return r;
    }
    if (out->kind == LITRYN_PRESENTATION_SIZE || out->kind == LITRYN_PRESENTATION_STRONG)
    {
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_publishing_names scope;
        litryn_quantity_evaluation evaluated;
        r = litryn_quantity_evaluate_named(
            s->allocator, source, id, authored, value,
            litryn_publishing_names_init(&scope, graph, source, id, authored), &budget, &evaluated);
        const litryn_quantity_rational *w = &evaluated.value.as.scalar;
        *readable = r == LITRYN_OK && evaluated.outcome == LITRYN_QUANTITY_EVALUATED &&
                    (out->kind == LITRYN_PRESENTATION_SIZE
                         ? evaluated.value.kind == LITRYN_QUANTITY_LENGTH
                         : evaluated.value.kind == LITRYN_QUANTITY_SCALAR && !w->negative &&
                               w->denominator == 1 && w->numerator && w->numerator <= 1000);
        if (*readable && out->kind == LITRYN_PRESENTATION_SIZE)
        {
            out->as.size = evaluated.value;
        }
        else if (*readable)
        {
            out->as.choice = (unsigned)w->numerator;
        }
        return r;
    }
    if (out->kind == LITRYN_PRESENTATION_EMPHASIS)
    {
        litryn_u32 scalar = 0;
        if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && !n.flags)
        {
            r = litryn_authored_result_scalar(authored, value, &scalar);
            *readable = r == LITRYN_OK;
            out->as.choice = scalar ? LITRYN_CONTENT_ITALIC : LITRYN_CONTENT_UPRIGHT;
        }
        else if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            /* `toggle`: italic over upright text, upright inside italic. */
            litryn_authored_name symbol;
            litryn_authored_origin word;
            char spelled[7] = {0};
            r = litryn_authored_result_name(authored, value, &symbol);
            r = r == LITRYN_OK ? litryn_authored_result_name_segment(authored, symbol, 0, &word)
                               : r;
            if (r == LITRYN_OK && word.length == 6)
            {
                r = litryn_authored_result_copy_origin(authored, &word, id, source, spelled);
            }
            *readable = r == LITRYN_OK && !strcmp(spelled, "toggle");
            out->as.choice = LITRYN_CONTENT_ITALIC_TOGGLE;
        }
        return r;
    }
    /* The language: a String, or a Symbol of one segment. */
    size_t length = 0;
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        litryn_vector text;
        litryn_vector_init(&text, s->allocator, 1, 1);
        size_t copied = 0;
        bool valid = false;
        r = litryn_authored_decode_string(source, id, authored, value, NULL, &text, &copied,
                                          &valid);
        if (r == LITRYN_OK && valid && text.length && text.length < 256)
        {
            memcpy(language, text.data, text.length);
            length = text.length;
        }
        litryn_vector_destroy(&text);
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        litryn_authored_name symbol;
        litryn_authored_origin segment;
        size_t segments = 0;
        r = litryn_authored_result_name(authored, value, &symbol);
        r = r == LITRYN_OK ? litryn_authored_result_name_segment_count(authored, symbol, &segments)
                           : r;
        r = r == LITRYN_OK && segments == 1
                ? litryn_authored_result_name_segment(authored, symbol, 0, &segment)
                : r;
        if (r == LITRYN_OK && segments == 1 && segment.length && segment.length < 256)
        {
            r = litryn_authored_result_copy_origin(authored, &segment, id, source, language);
            length = segment.length;
        }
    }
    *readable = r == LITRYN_OK && length && litryn_presentation_language(language, length);
    out->as.text.data = language;
    out->as.text.length = *readable ? length : 0;
    return r;
}

static const litryn_presentation_property style_text_properties[] = {
    [LITRYN_PUBLISHING_STYLE_SIZE] = LITRYN_PRESENTATION_SIZE,
    [LITRYN_PUBLISHING_STYLE_LANGUAGE] = LITRYN_PRESENTATION_LANGUAGE,
    [LITRYN_PUBLISHING_STYLE_WEIGHT] = LITRYN_PRESENTATION_STRONG,
    [LITRYN_PUBLISHING_STYLE_ITALIC] = LITRYN_PRESENTATION_EMPHASIS};

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    bool equal = false;
    return litryn_quantity_equal((litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a},
                                 (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = b},
                                 &equal) == LITRYN_OK &&
           equal;
}

static litryn_result style_inherited_read(litryn_editor_session *s, const litryn_publishing *graph,
                                          const litryn_publishing_view *view, style_inherited *out)
{
    const litryn_typography_baseline *baseline = litryn_live_baseline(s->live);
    *out = (style_inherited){.known = (1u << LITRYN_PUBLISHING_STYLE_SIZE) |
                                      (1u << LITRYN_PUBLISHING_STYLE_WEIGHT) |
                                      (1u << LITRYN_PUBLISHING_STYLE_ITALIC),
                             .size = baseline->font_size,
                             .weight = litryn_typography_weight_number(baseline->weight),
                             .italic = baseline->style == LITRYN_TYPOGRAPHY_ITALIC};
    if (baseline->language_length && baseline->language_length < sizeof(out->language))
    {
        memcpy(out->language, baseline->language, baseline->language_length);
        out->language_length = baseline->language_length;
        if (litryn_presentation_language(out->language, out->language_length))
        {
            out->known |= 1u << LITRYN_PUBLISHING_STYLE_LANGUAGE;
        }
    }
    /* The document's style chain, nearest first, of any length (the graph refuses a cycle). */
    size_t depth = 0;
    for (size_t at = view->document_style; at != SIZE_MAX && depth < view->style_count;
         at = view->styles[at].base)
    {
        ++depth;
    }
    size_t *chain = NULL;
    litryn_result r = depth ? litryn_allocate(s->allocator, depth * sizeof(size_t),
                                              _Alignof(size_t), (void **)&chain)
                            : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t held = 0;
    for (size_t at = view->document_style; at != SIZE_MAX && held < depth;
         at = view->styles[at].base)
    {
        chain[held++] = at;
    }
    /* Text inherits from the farthest in: a nearer style's value replaces, an em size scales and
     * `toggle` flips what it stands on. */
    for (size_t k = depth; r == LITRYN_OK && k-- > 0;)
    {
        const litryn_publishing_style *style = &view->styles[chain[k]];
        for (size_t v = 0;
             r == LITRYN_OK && v < sizeof(style_text_properties) / sizeof(*style_text_properties);
             ++v)
        {
            const litryn_presentation_property property = style_text_properties[v];
            litryn_content_property typed = {.kind = property};
            unsigned char language[256];
            bool written = false, readable = false;
            if (style->library)
            {
                for (size_t t = 0; t < style->library->typed_count; ++t)
                {
                    if (style->library->typed[t].kind == property)
                    {
                        typed = style->library->typed[t];
                        written = readable = true;
                    }
                }
            }
            else if (style->property_specified & (1u << property))
            {
                written = true;
                litryn_authored_handle value = litryn_authored_handle_null();
                if (!style->whole.source_entry) /* Another file's is read in its own session. */
                {
                    r = written_property(litryn_live_authored(s->live), litryn_live_source(s->live),
                                         view->source_id, graph, style->properties, property,
                                         &value);
                }
                if (r == LITRYN_OK && litryn_authored_handle_is_valid(value))
                {
                    r = written_text(s, view->source_id, graph, value, &typed, language, &readable);
                }
            }
            if (!written || r != LITRYN_OK)
            {
                continue;
            }
            const unsigned bit = 1u << v;
            if (readable && property == LITRYN_PRESENTATION_SIZE)
            {
                const litryn_quantity_length size = typed.as.size.as.length;
                litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
                litryn_quantity_length resolved = size;
                if (size.em.numerator && (out->known & bit))
                {
                    r = litryn_quantity_resolve_em(size, out->size, &outcome, &resolved);
                }
                readable = r == LITRYN_OK && outcome == LITRYN_QUANTITY_EVALUATED &&
                           (!size.em.numerator || (out->known & bit));
                out->size = resolved;
            }
            else if (readable && property == LITRYN_PRESENTATION_LANGUAGE &&
                     typed.as.text.length < sizeof(out->language))
            {
                memcpy(out->language, typed.as.text.data, typed.as.text.length);
                out->language_length = typed.as.text.length;
                readable = litryn_presentation_language(out->language, out->language_length);
            }
            else if (property == LITRYN_PRESENTATION_LANGUAGE)
            {
                readable = false;
            }
            else if (readable && property == LITRYN_PRESENTATION_STRONG)
            {
                out->weight = typed.as.choice;
            }
            else if (readable)
            {
                readable = typed.as.choice != LITRYN_CONTENT_ITALIC_TOGGLE || (out->known & bit);
                out->italic = typed.as.choice == LITRYN_CONTENT_ITALIC_TOGGLE
                                  ? !out->italic
                                  : typed.as.choice == LITRYN_CONTENT_ITALIC;
            }
            out->known = readable ? out->known | bit : out->known & ~bit;
        }
    }
    /* A paragraph field is the nearest style's that writes it; unwritten, the native default a
     * clear bit keeps, and for a length layout's (litryn_publishing_paragraph_default) where it is
     * one whatever the paragraph's role: a heading's space before is its own. */
    static const size_t paragraph_values[][2] = {
        {LITRYN_PUBLISHING_STYLE_LEADING, LITRYN_PUBLISHING_LEADING},
        {LITRYN_PUBLISHING_STYLE_SPACE_BEFORE, LITRYN_PUBLISHING_SPACE_BEFORE},
        {LITRYN_PUBLISHING_STYLE_SPACE_AFTER, LITRYN_PUBLISHING_SPACE_AFTER},
        {LITRYN_PUBLISHING_STYLE_BREAK_BEFORE, LITRYN_PUBLISHING_BREAK_BEFORE},
        {LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT, LITRYN_PUBLISHING_KEEP_WITH_NEXT},
        {LITRYN_PUBLISHING_STYLE_ORPHANS, LITRYN_PUBLISHING_ORPHANS},
        {LITRYN_PUBLISHING_STYLE_WIDOWS, LITRYN_PUBLISHING_WIDOWS}};
    for (size_t v = 0; v < sizeof(paragraph_values) / sizeof(*paragraph_values); ++v)
    {
        const size_t field = paragraph_values[v][1];
        bool found = field >= LITRYN_PUBLISHING_PARAGRAPH_LENGTHS;
        for (size_t k = 0; k < depth; ++k)
        {
            const litryn_publishing_paragraph *written = &view->styles[chain[k]].paragraph;
            if (written->specified & (1u << field))
            {
                if (field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS)
                {
                    out->paragraph.lengths[field] = written->lengths[field];
                }
                out->paragraph.break_before = field == LITRYN_PUBLISHING_BREAK_BEFORE
                                                  ? written->break_before
                                                  : out->paragraph.break_before;
                out->paragraph.keep_with_next = field == LITRYN_PUBLISHING_KEEP_WITH_NEXT
                                                    ? written->keep_with_next
                                                    : out->paragraph.keep_with_next;
                out->paragraph.orphans =
                    field == LITRYN_PUBLISHING_ORPHANS ? written->orphans : out->paragraph.orphans;
                out->paragraph.widows =
                    field == LITRYN_PUBLISHING_WIDOWS ? written->widows : out->paragraph.widows;
                found = true;
                break;
            }
        }
        const litryn_publishing_paragraph_field length_field =
            (litryn_publishing_paragraph_field)field;
        litryn_quantity_length text, heading;
        if (!found && litryn_publishing_paragraph_default(length_field, 0, &text) &&
            litryn_publishing_paragraph_default(length_field, 1, &heading) &&
            same_length(text, heading))
        {
            out->paragraph.lengths[field] = text;
            found = true;
        }
        out->known |= found ? 1u << paragraph_values[v][0] : 0;
    }
    if (chain)
    {
        litryn_deallocate(s->allocator, chain, depth * sizeof(size_t), _Alignof(size_t));
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    return litryn_composition_resolve_scope(
        s->allocator, litryn_live_source(s->live), view->source_id, litryn_live_authored(s->live),
        &budget, graph, SIZE_MAX, NULL, litryn_authored_handle_null(), &out->composition);
}

/* Two paragraph lengths alike for text of `size` (NULL when unknown): an em of it resolved, so a
 * written 0.5em and an inherited 6pt are one value at 12pt. */
static bool same_length_at(litryn_quantity_length a, litryn_quantity_length b,
                           const litryn_quantity_length *size)
{
    if (same_length(a, b))
    {
        return true;
    }
    litryn_quantity_outcome at = LITRYN_QUANTITY_EVALUATED, bt = LITRYN_QUANTITY_EVALUATED;
    litryn_quantity_length ra, rb;
    return size && (a.em.numerator || b.em.numerator) &&
           litryn_quantity_resolve_em(a, *size, &at, &ra) == LITRYN_OK &&
           litryn_quantity_resolve_em(b, *size, &bt, &rb) == LITRYN_OK &&
           at == LITRYN_QUANTITY_EVALUATED && bt == LITRYN_QUANTITY_EVALUATED &&
           same_length(ra, rb);
}

/* The command's values less those the new style would have without them. */
static unsigned style_values_changed(const style_inherited *inherited,
                                     const litryn_publishing_style_values *values)
{
    unsigned written = values->written;
    /* The new style's font size: its own, an em of it over what it inherits, else that. */
    const unsigned sized = 1u << LITRYN_PUBLISHING_STYLE_SIZE;
    litryn_quantity_length own = inherited->size;
    litryn_quantity_outcome outcome = LITRYN_QUANTITY_EVALUATED;
    bool size_known = (inherited->known & sized) != 0;
    if (written & sized)
    {
        own = values->size;
        size_known = !values->size.em.numerator ||
                     (size_known &&
                      litryn_quantity_resolve_em(values->size, inherited->size, &outcome, &own) ==
                          LITRYN_OK &&
                      outcome == LITRYN_QUANTITY_EVALUATED);
    }
    const litryn_quantity_length *size = size_known ? &own : NULL;
    for (unsigned k = 0; k < LITRYN_PUBLISHING_STYLE_VALUE_COUNT; ++k)
    {
        if (!(written & inherited->known & (1u << k)))
        {
            continue;
        }
        const litryn_publishing_paragraph *p = &inherited->paragraph;
        unsigned char language[256];
        bool same = false;
        switch ((litryn_publishing_style_value)k)
        {
            case LITRYN_PUBLISHING_STYLE_SIZE:
                same = same_length(inherited->size, values->size);
                break;
            case LITRYN_PUBLISHING_STYLE_LANGUAGE:
                same = values->language && values->language_length == inherited->language_length &&
                       values->language_length <= sizeof(language) &&
                       (memcpy(language, values->language, values->language_length),
                        litryn_presentation_language(language, values->language_length)) &&
                       !memcmp(language, inherited->language, values->language_length);
                break;
            case LITRYN_PUBLISHING_STYLE_WEIGHT:
                same = values->weight == inherited->weight;
                break;
            case LITRYN_PUBLISHING_STYLE_ITALIC:
                same = values->italic == inherited->italic;
                break;
            case LITRYN_PUBLISHING_STYLE_LEADING:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_LEADING], values->leading, size);
                break;
            case LITRYN_PUBLISHING_STYLE_SPACE_BEFORE:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_SPACE_BEFORE],
                                      values->space_before, size);
                break;
            case LITRYN_PUBLISHING_STYLE_SPACE_AFTER:
                same = same_length_at(p->lengths[LITRYN_PUBLISHING_SPACE_AFTER],
                                      values->space_after, size);
                break;
            case LITRYN_PUBLISHING_STYLE_BREAK_BEFORE:
                same = values->break_before == p->break_before;
                break;
            case LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT:
                same = values->keep_with_next == p->keep_with_next;
                break;
            case LITRYN_PUBLISHING_STYLE_ORPHANS:
                same = values->orphans == p->orphans;
                break;
            case LITRYN_PUBLISHING_STYLE_WIDOWS:
                same = values->widows == p->widows;
                break;
            case LITRYN_PUBLISHING_STYLE_VALUE_COUNT:
                break;
        }
        written &= same ? ~(1u << k) : ~0u;
    }
    return written;
}

/* The composition fields of `count` given whose value differs from what the target, inheriting
 * `inherited`, would have, kept in their order; all of them when `inherited` is refused. */
static size_t composition_changed(const litryn_composition_resolution *inherited,
                                  const litryn_composition_field *fields, const long *values,
                                  size_t count, litryn_composition_field *kept_fields,
                                  long *kept_values)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        /* What the target has for this field with the set's others written: a value one field
         * resolves by another (the hyphen penalty a style leaves unset follows its alignment,
         * litryn_composition_settle) is read as the target would then resolve it. */
        litryn_composition_spec target = inherited->spec;
        for (size_t j = 0; j < count; ++j)
        {
            if (j != i)
            {
                (void)litryn_composition_set(&target, fields[j], values[j]);
            }
        }
        if (inherited->outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
            litryn_composition_value(&target, fields[i]) != values[i])
        {
            kept_fields[kept] = fields[i];
            kept_values[kept++] = values[i];
        }
    }
    return kept;
}

/* A new named style holding the command's values that change what it would otherwise have: one
 * source declaration, one Undo step. */
static litryn_result style_create_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    if (!c->style_values || c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    style_inherited inherited;
    r = r == LITRYN_OK ? style_inherited_read(s, report.result, &view, &inherited) : r;
    litryn_publishing_style_values values = *c->style_values;
    char composition[640] = {0};
    if (r == LITRYN_OK)
    {
        values.written = style_values_changed(&inherited, &values);
        litryn_composition_field fields[LITRYN_COMPOSITION_FIELD_COUNT];
        long amounts[LITRYN_COMPOSITION_FIELD_COUNT];
        const size_t count =
            composition_changed(&inherited.composition, c->composition_fields,
                                c->composition_values, c->composition_count, fields, amounts);
        /* Every given field is checked as given, then only the changes are written. */
        litryn_composition_spec spec;
        r = c->composition_count
                ? litryn_composition_options_text(c->composition_fields, c->composition_values,
                                                  c->composition_count, false, &spec, composition,
                                                  sizeof(composition))
                : LITRYN_OK;
        composition[0] = 0;
        r = r == LITRYN_OK && count
                ? litryn_composition_options_text(fields, amounts, count, false, &spec, composition,
                                                  sizeof(composition))
                : r;
    }
    values.composition = composition;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    /* The style's id and its language's tag, however long, beside its other values. */
    const size_t named = strlen(c->style);
    r = r != LITRYN_OK ? r
        : values.language_length > SIZE_MAX / 4 - named
            ? LITRYN_ERROR_OVERFLOW
            : edit_room(&room, named + values.language_length, 2048, &bytes, &capacity);
    litryn_source_edit edit;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_create_style(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, c->style, &values, bytes,
                                           capacity, &edit, c->compact_source);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, 1, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

static litryn_result document_style_first(litryn_editor_session *s, const litryn_editor_command *c,
                                          bool *handled, litryn_live_update *out);

static litryn_result style_declaration_command(litryn_editor_session *s,
                                               const litryn_editor_command *c,
                                               litryn_live_update *out)
{
    /* The document's style, `\\document`'s own options (LANGUAGE §6), as any style once it has
     * an option list. */
    const char *named = c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH ? c->text : c->style;
    const size_t named_length =
        c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH ? c->length : strlen(c->style);
    if (named && named_length == sizeof(LITRYN_PUBLISHING_DOCUMENT_STYLE) - 1 &&
        !memcmp(named, LITRYN_PUBLISHING_DOCUMENT_STYLE, named_length))
    {
        bool handled = false;
        const litryn_result first = document_style_first(s, c, &handled, out);
        if (first != LITRYN_OK || handled)
        {
            return first;
        }
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    /* A property's text spelled takes at most four bytes a byte (a family list's separator
     * becoming `", "`). */
    const size_t text = c->kind == LITRYN_EDITOR_STYLE_PROPERTY ? c->property.length : 0;
    r = r == LITRYN_OK && text > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    r = r == LITRYN_OK ? edit_room(&room, strlen(c->style) + 4 * text, 640, &bytes, &capacity) : r;
    litryn_publishing_style_plan plan;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_COMPOSITION && !c->composition_inherit)
    {
        /* The style as the document's style and its own chain merge it. */
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution now;
        r = litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live),
                                             view.source_id, litryn_live_authored(s->live), &budget,
                                             report.result, SIZE_MAX, c->style,
                                             litryn_authored_handle_null(), &now);
        if (r == LITRYN_OK &&
            !composition_admits(&now, c->composition_field, c->composition_amount, false))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_COMPOSITION)
    {
        r = litryn_composition_style_plan(s->allocator, litryn_live_source(s->live), view.source_id,
                                          litryn_live_authored(s->live), report.result, c->revision,
                                          c->style, c->composition_field, c->composition_amount,
                                          c->composition_inherit, bytes, capacity, &plan);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        r = litryn_publishing_style_property(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, c->style, c->property,
                                             bytes, capacity, &plan);
    }
    else if (r == LITRYN_OK)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = text_name(&id, c);
        /* A first line's style is a style's name (LANGUAGE §4), the command's style. */
        r = r != LITRYN_OK ? r
            : c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                ? litryn_publishing_style_first_line(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->paragraph_inherit ? NULL : c->style, bytes, capacity, &plan)
                : litryn_publishing_style_paragraph(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->paragraph_field, c->paragraph_inherit, c->paragraph_length,
                      c->paragraph_choice, bytes, capacity, &plan);
        litryn_spelling_destroy(&id);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

static litryn_result frame_geometry_command(litryn_editor_session *s,
                                            const litryn_editor_command *c, litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? text_name(&id, c) : r;
    char bytes[64 * LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_publishing_geometry_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_frame_geometry(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, id.bytes, c->frame_fields,
                                             c->frame_lengths, bytes, sizeof(bytes), &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&id);
    return r;
}

static litryn_result frame_thread_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? text_name(&id, c) : r;
    /* Each frame's spelling: its next frame's ID and "next:," (sized to the thread, DEVELOPMENT "No
     * artificial limits"). */
    size_t names = 0;
    for (size_t i = 0; i < c->frame_count; ++i)
    {
        names += strlen(c->frame_order[i]) + 8;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, names, 1, &bytes, &capacity) : r;
    litryn_publishing_thread_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_thread(report.result, litryn_live_source(s->live), view.source_id,
                                     c->revision, id.bytes, c->frame_order, c->frame_count, bytes,
                                     capacity, &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_publishing_thread_plan_destroy(&plan);
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* A shape drawn on a paginate's page (EDITOR_APP "Drawing on a paginate's page"): written free
 * at the start of the text line under its top left, its `x` and `y` its drawn place from that
 * line's column's left edge and top (litryn_live_free_anchor); its size as drawn. One structural
 * edit, one Undo step. */
static litryn_result free_graphic(litryn_editor_session *s, const litryn_editor_command *c,
                                  const litryn_publishing *graph, size_t page,
                                  litryn_live_update *out)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    litryn_live_free_place place = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_live_free_anchor(s->live, c->revision, graph, page, c->graphic->lengths, &place);
    }
    litryn_publishing_graphic shape = *c->graphic;
    shape.lengths[0] = place.x;
    shape.lengths[1] = place.y;
    char bytes[1024];
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_free_graphic(graph, litryn_live_source(s->live), view.source_id,
                                           c->revision, &shape, place.at, bytes, sizeof(bytes),
                                           &plan);
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    return r;
}

/* The current publication's graph (*report, to destroy whatever the outcome) and the object in
 * the text of the story named `story` (`length` bytes) that is its figure `figure`
 * (litryn_live_text_object_at). */
static litryn_result text_object_find(litryn_editor_session *s, litryn_u64 revision,
                                      const char *story, size_t length, size_t figure,
                                      litryn_publishing_report *report,
                                      litryn_publishing_view *view, litryn_live_text_object *out)
{
    litryn_result r = litryn_editor_session_publishing(s, revision, report);
    if (r == LITRYN_OK)
    {
        r = report->outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report->result, view)
                                                       : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t found = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < view->story_count; ++i)
    {
        found = strlen(view->stories[i].id) == length && !memcmp(view->stories[i].id, story, length)
                    ? i
                    : found;
    }
    r = r == LITRYN_OK && found == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    return r == LITRYN_OK ? litryn_live_text_object_at(s->live, revision, found, figure, out) : r;
}

/* Option `key`'s value on `command` as written, an exact length (none: *written false, *out
 * unchanged); a name or a share of the line refuses (RELATIONSHIP). */
static litryn_result written_length(litryn_editor_session *s, litryn_source_id id,
                                    litryn_authored_handle command, const char *key,
                                    litryn_authored_origin *origin, bool *written,
                                    litryn_quantity_length *out)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_handle value = {0};
    litryn_result r = litryn_semantic_option_origin(litryn_live_source(s->live), id, authored,
                                                    command, key, origin);
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_option_value(litryn_live_source(s->live), id, authored, command, key,
                                         &value);
    }
    *written = r == LITRYN_OK && litryn_authored_handle_is_valid(value);
    if (*written)
    {
        litryn_quantity_evaluation e;
        r = litryn_quantity_evaluate(s->allocator, litryn_live_source(s->live), id, authored, value,
                                     NULL, &e);
        if (r == LITRYN_OK &&
            (e.outcome != LITRYN_QUANTITY_EVALUATED || e.value.kind != LITRYN_QUANTITY_LENGTH ||
             e.value.as.length.em.numerator))
        {
            r = LITRYN_ERROR_RELATIONSHIP;
        }
        *out = r == LITRYN_OK ? e.value.as.length : *out;
    }
    return r;
}

/* A free group, bare \\image, artwork use or visual call moved (its `x` and `y`) or, a group
 * holding an image or a bare image, resized (its `width` and `height`; an image's one written
 * length, its width when it writes none, the other following) by `delta`: its options written
 * exactly, as one edit. An unwritten `x` or `y` is zero, an unwritten size its laid-out box's; a
 * size must stay positive. A group fitting nothing is given `fit: stretch` with its size, so that
 * its image takes the box dragged, as the handle showed it. A group holding an artwork, a use or a
 * call is not resized: its artwork sizes it. */
static litryn_result free_options_move(litryn_editor_session *s, litryn_u64 revision,
                                       litryn_source_id id, const litryn_live_text_object *o,
                                       const char *name, const litryn_quantity_length delta[2],
                                       bool resize, litryn_vector *bytes, litryn_source_edit *edit)
{
    const bool group = !strncmp(name, "\\group", 6), image = !strncmp(name, "\\image", 6);
    if (resize && !o->sized)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Its artwork, as it is, sizes it. */
    }
    static const char *const keys[2][2] = {{"x", "y"}, {"width", "height"}};
    litryn_quantity_length values[2] = {
        resize ? o->size[0]
               : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}},
        resize ? o->size[1]
               : (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}}};
    bool written[2] = {false, false};
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        litryn_authored_origin origin;
        r = written_length(s, id, o->command, keys[resize][k], &origin, &written[k], &values[k]);
    }
    /* An image sizes by one length: its height when that alone is written, else its width. */
    const size_t first = image && resize && written[1] && !written[0] ? 1 : 0;
    const size_t last = image && resize ? first + 1 : 2;
    char spelled[2][128];
    litryn_option_change changes[3];
    size_t count = 0;
    for (size_t k = first; r == LITRYN_OK && k < last; ++k)
    {
        litryn_quantity_outcome outcome;
        litryn_quantity sum;
        r = litryn_quantity_binary(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = values[k]},
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = delta[k]},
            LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum);
        if (r == LITRYN_OK &&
            (outcome != LITRYN_QUANTITY_EVALUATED ||
             (resize && (sum.as.length.absolute.negative || !sum.as.length.absolute.numerator))))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = r == LITRYN_OK
                ? litryn_publishing_length_spelling(sum.as.length, spelled[k], sizeof(spelled[k]))
                : r;
        if (r == LITRYN_OK)
        {
            changes[count++] = (litryn_option_change){.name = keys[resize][k],
                                                      .spelling = (const unsigned char *)spelled[k],
                                                      .length = strlen(spelled[k])};
        }
    }
    litryn_authored_origin fit;
    if (r == LITRYN_OK && resize && group &&
        litryn_semantic_option_origin(litryn_live_source(s->live), id,
                                      litryn_live_authored(s->live), o->command, "fit",
                                      &fit) == LITRYN_OK &&
        !fit.length)
    {
        changes[count++] = (litryn_option_change){
            .name = "fit", .spelling = (const unsigned char *)"stretch", .length = 7};
    }
    return r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id,
                                                revision, litryn_live_authored(s->live), o->command,
                                                NULL, changes, count, bytes, edit)
                          : r;
}

/* A free object moved or resized with Select (EDITOR_APP "Objects in text"): found by its story
 * and its index among the story's figures in the current publication, its values displaced
 * exactly. A drawn rectangle, ellipse or line is moved or resized as drawn
 * (litryn_publishing_free_graphic_move); any other free object by its options
 * (free_options_move). One structural edit, one Undo step. */
static litryn_result free_move_command(litryn_editor_session *s, const litryn_editor_command *c,
                                       litryn_live_update *out)
{
    if (c->length <= 16 || c->to > 1 || memchr((const char *)c->text + 16, 0, c->length - 16))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *t = c->text;
    litryn_quantity_length delta[2];
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_u64 word = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            word = word << 8 | t[8 * k + i];
        }
        const bool negative = word >> 63;
        const litryn_u64 magnitude = negative ? 0u - word : word;
        if (magnitude > (litryn_u64)64 * 1000000u)
        {
            return LITRYN_ERROR_LIMIT;
        }
        /* In lowest terms, as every exact length is. */
        litryn_u64 n = magnitude, d = 64;
        while (n && !(n & 1u) && d > 1)
        {
            n >>= 1;
            d >>= 1;
        }
        delta[k] = (litryn_quantity_length){.absolute = {n, n ? d : 1, negative && n},
                                            .em = {0, 1, false}};
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, (const char *)t + 16, c->length - 16,
                                       c->from, &report, &view, &o);
    r = r == LITRYN_OK && !o.free ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    /* Its command's name, which says how it is drawn. */
    char name[12] = {0};
    const litryn_authored_origin head = {.start = o.at, .length = o.length < 11 ? o.length : 11};
    r = r == LITRYN_OK
            ? litryn_authored_result_copy_origin(litryn_live_authored(s->live), &head,
                                                 view.source_id, litryn_live_source(s->live), name)
            : r;
    const bool drawn = !strncmp(name, "\\rectangle(", 11) || !strncmp(name, "\\ellipse(", 9) ||
                       !strncmp(name, "\\line(", 6);
    /* A drawn shape's `x` and `y` as written, exact: a name or a share of the line refuses. */
    litryn_authored_origin origins[2] = {{0}, {0}};
    litryn_quantity_length place[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                       {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    for (size_t k = 0; r == LITRYN_OK && drawn && !c->to && k < 2; ++k)
    {
        bool written = false;
        r = written_length(s, view.source_id, o.command, k ? "y" : "x", &origins[k], &written,
                           &place[k]);
    }
    char bytes[8192];
    litryn_publishing_graphic_plan plan = {0};
    litryn_vector spelled = {0};
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK && drawn)
    {
        r = litryn_publishing_free_graphic_move(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, o.at, origins, place,
                                                delta, c->to, bytes, sizeof(bytes), &plan);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&spelled, s->allocator, 1, 1);
        r = r == LITRYN_OK ? free_options_move(s, c->revision, view.source_id, &o, name, delta,
                                               c->to, &spelled, &edit)
                           : r;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = drawn ? litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits,
                                                 plan.count, out)
                  : litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                                 edit.delete_length || edit.insert_length ? 1 : 0,
                                                 out);
    }
    litryn_vector_destroy(&spelled);
    return r;
}

/* The options Properties writes on an object in text (EDITOR_APP "Objects in text"). */
static const char *const text_object_options[] = {
    "x", "y", "width", "height", "fill", "stroke", "wrap", "anchor", "align", "span", "alt"};

static bool text_object_option(const char *name)
{
    for (size_t k = 0; k < sizeof(text_object_options) / sizeof(text_object_options[0]); ++k)
    {
        if (!strcmp(name, text_object_options[k]))
        {
            return true;
        }
    }
    return false;
}

/* An object in text given options from Properties: each written as spelled, or removed when its
 * spelling is empty. A change of `anchor` converts what the new anchor reads otherwise or not at
 * all (LANGUAGE "Anchored objects"): to `free` its `align` and `span` go, which a free object
 * takes none of; from `free` its `x` and `y` go, its place from its line, which the new anchor
 * gives it; `inline` (written as no anchor) takes no wrap either; `above`, `top` or `bottom`
 * stand on lines of their own, so a blank line parts it from text written before or after it on
 * its lines. An option the person also changes is written as given. One structural edit, one Undo
 * step; an edit that leaves a problem refuses, naming it. */
static litryn_result text_object_set_command(litryn_editor_session *s,
                                             const litryn_editor_command *c,
                                             litryn_editor_receipt *receipt)
{
    enum
    {
        MOST = 16
    };

    const char *text = (const char *)c->text, *end = text + c->length;
    const char *gap = c->length ? memchr(text, 0, c->length) : NULL;
    if (!gap || end[-1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_option_change changes[MOST];
    size_t count = 0;
    const char *anchor = NULL;
    for (const char *at = gap + 1; at < end;)
    {
        const char *name = at, *value = name + strlen(name) + 1;
        if (value >= end || count == MOST - 4 || !text_object_option(name))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0; k < count; ++k)
        {
            if (!strcmp(changes[k].name, name))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* `inline` is the default anchor, written as none. */
        const bool inline_anchor = !strcmp(name, "anchor") && !strcmp(value, "inline");
        const size_t length = inline_anchor ? 0 : strlen(value);
        anchor = !strcmp(name, "anchor") ? value : anchor;
        changes[count++] =
            (litryn_option_change){.name = name,
                                   .spelling = length ? (const unsigned char *)value : NULL,
                                   .length = length};
        at = value + strlen(value) + 1;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r =
        text_object_find(s, c->revision, text, (size_t)(gap - text), c->from, &report, &view, &o);
    const litryn_source_id id = view.source_id;
    litryn_publishing_report_destroy(&report);
    /* The anchor's conversion: each option it drops that is written and not changed besides. */
    const bool to_free = anchor && !strcmp(anchor, "free");
    const bool to_inline = anchor && (!*anchor || !strcmp(anchor, "inline"));
    static const char *const dropped[] = {"align", "span", "x", "y", "wrap"};
    for (size_t d = 0; r == LITRYN_OK && anchor && d < 5; ++d)
    {
        const bool drop = d < 2 ? to_free || to_inline : d < 4 ? o.free && !to_free : to_inline;
        bool given = false, written = false;
        for (size_t k = 0; k < count; ++k)
        {
            given = given || !strcmp(changes[k].name, dropped[d]);
        }
        litryn_authored_origin origin;
        litryn_authored_handle value = {0};
        if (drop && !given)
        {
            r = litryn_semantic_option_origin(litryn_live_source(s->live), id,
                                              litryn_live_authored(s->live), o.command, dropped[d],
                                              &origin);
            r = r == LITRYN_OK ? litryn_semantic_option_value(litryn_live_source(s->live), id,
                                                              litryn_live_authored(s->live),
                                                              o.command, dropped[d], &value)
                               : r;
            written = r == LITRYN_OK && litryn_authored_handle_is_valid(value);
        }
        if (written)
        {
            changes[count++] = (litryn_option_change){.name = dropped[d]};
        }
    }
    litryn_vector bytes = {0};
    litryn_source_edit edit = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id,
                                             c->revision, litryn_live_authored(s->live), o.command,
                                             NULL, changes, count, &bytes, &edit)
                       : r;
    /* On lines of its own: a blank line before it after what its paragraph holds before it, and
     * after it before what its line or the next holds after it. */
    litryn_source_edit edits[3];
    size_t parts = 0;
    const bool apart =
        anchor && (!strcmp(anchor, "above") || !strcmp(anchor, "top") || !strcmp(anchor, "bottom"));
    unsigned char after[2] = {'\n', '\n'};
    const size_t end_at = o.at + o.length, source_length = litryn_live_get(s->live).source_length;
    const size_t follow = r == LITRYN_OK && source_length - end_at < 2 ? source_length - end_at : 2;
    r = r == LITRYN_OK && apart && follow
            ? litryn_source_copy(litryn_live_source(s->live), c->revision, end_at, follow, after)
            : r;
    /* Before it as after: what its line holds before it (text or another object) is parted from it
     * by a blank line, the space written between them going with it. */
    unsigned char prior[2] = {'\n', '\n'};
    const size_t back = r == LITRYN_OK && o.at < 2 ? o.at : 2;
    r = r == LITRYN_OK && apart && back
            ? litryn_source_copy(litryn_live_source(s->live), c->revision, o.at - back, back,
                                 prior + 2 - back)
            : r;
    if (apart && back && prior[1] != '\n' && prior[1] != '{')
    {
        const size_t space = prior[1] == ' ';
        edits[parts++] = (litryn_source_edit){
            .start = o.at - space, .delete_length = space, .insert = "\n\n", .insert_length = 2};
    }
    else if (apart && back == 2 && prior[1] == '\n' && prior[0] != '\n' && prior[0] != '{')
    {
        edits[parts++] = (litryn_source_edit){.start = o.at, .insert = "\n", .insert_length = 1};
    }
    if (edit.delete_length || edit.insert_length)
    {
        edits[parts++] = edit;
    }
    if (apart && follow && after[0] != '\n' && after[0] != '}')
    {
        const size_t space = after[0] == ' ';
        edits[parts++] = (litryn_source_edit){
            .start = end_at, .delete_length = space, .insert = "\n\n", .insert_length = 2};
    }
    else if (apart && follow == 2 && after[0] == '\n' && after[1] != '\n' && after[1] != '}')
    {
        edits[parts++] =
            (litryn_source_edit){.start = end_at + 1, .insert = "\n", .insert_length = 1};
    }
    const bool changed = r == LITRYN_OK && parts;
    if (changed)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = proposal_edits_resolve(s, edits, parts, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && changed)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, parts,
                                         &receipt->update);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

static litryn_result graphic_command(litryn_editor_session *s, const litryn_editor_command *c,
                                     litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A new shape on a paginate's page goes into its text, free beside a line. */
    size_t page = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && c->graphic->page_id && i < view.page_count; ++i)
    {
        page = !strcmp(view.pages[i].id, c->graphic->page_id) ? i : page;
    }
    if (r == LITRYN_OK && c->graphic_operation == LITRYN_PUBLISHING_GRAPHIC_CREATE &&
        page < view.page_count && view.pages[page].sequence != SIZE_MAX)
    {
        r = free_graphic(s, c, report.result, page, out);
        litryn_publishing_report_destroy(&report);
        return r;
    }
    char bytes[8192];
    litryn_publishing_graphic_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_edit(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->graphic_operation, c->graphic, bytes, sizeof(bytes), &plan, c->compact_source);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    return r;
}

static litryn_result decorations_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling owner;
    litryn_spelling_init(&owner, s->allocator);
    r = r == LITRYN_OK ? text_name(&owner, c) : r;
    /* Each artwork's name and its separator. */
    size_t names = 0;
    for (size_t i = 0; i < c->decoration_count; ++i)
    {
        names += strlen(c->decorations[i]) + 2;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, names, 1280, &bytes, &capacity) : r;
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_owner_decorations(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, owner.bytes,
            c->decorations, c->decoration_count, bytes, capacity, &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&owner);
    return r;
}

static litryn_result page_order_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_editor_receipt *receipt)
{
    litryn_live_update *out = &receipt->update;
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    litryn_publishing_page_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_reorder_pages(s->allocator, report.result,
                                            litryn_live_source(s->live), view.source_id,
                                            c->revision, c->page_order, c->page_count, &plan);
        /* In a book, another file's page or paginate stands: it moves in its own session. */
        receipt->tree_refusal =
            plan.included ? LITRYN_PUBLISHING_TREE_INCLUDED : receipt->tree_refusal;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = litryn_live_apply_planned(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                      out);
    }
    litryn_publishing_page_plan_destroy(&plan);
    return r;
}

/* Whether the source with its edits applied, in order and overlapping none, would still form a
 * graph: the one check a free-form expression needs, since no planner can know what its text
 * means. Builds and keeps nothing. `problem`, when given, receives the problem code a refused
 * graph names, else zero. */
static litryn_result proposal_edits_resolve(litryn_editor_session *s,
                                            const litryn_source_edit *edits, size_t count,
                                            bool *resolves, unsigned *problem)
{
    const litryn_source *current = litryn_live_source(s->live);
    const litryn_u64 revision = litryn_source_revision(current);
    const size_t length = litryn_source_length(current);
    /* The proposed length: every edit in order, inside the source and overlapping none. */
    size_t proposed_length = length;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t floor = i ? edits[i - 1].start + edits[i - 1].delete_length : 0;
        if (edits[i].start < floor || edits[i].start > length ||
            edits[i].delete_length > length - edits[i].start ||
            edits[i].insert_length > SIZE_MAX - proposed_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        proposed_length = proposed_length - edits[i].delete_length + edits[i].insert_length;
    }
    litryn_vector proposed = {0};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_publishing_report graph = {0};
    litryn_library_book book = {0};
    *resolves = false;
    litryn_result r = litryn_vector_init(&proposed, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&proposed, proposed_length ? proposed_length : 1);
    }
    unsigned char *bytes = proposed.data;
    size_t read = 0;
    size_t written = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t upto = i < count ? edits[i].start : length;
        r = litryn_source_copy(current, revision, read, upto - read, bytes + written);
        written += upto - read;
        if (r == LITRYN_OK && i < count)
        {
            if (edits[i].insert_length) /* A removal inserts nothing, and may name no bytes. */
            {
                memcpy(bytes + written, edits[i].insert, edits[i].insert_length);
            }
            written += edits[i].insert_length;
            read = upto + edits[i].delete_length;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_create(s->allocator, proposed.data, proposed_length, &source);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(s->allocator, &tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(s->allocator, &syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(tokens, source, litryn_source_revision(source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source));
    }
    if (r == LITRYN_OK && !litryn_syntax_tree_diagnostic_count(syntax))
    {
        const litryn_source_id id = {11105};
        r = litryn_authored_lower_full(s->allocator, source, syntax, id, &authored);
        /* A book's proposal composes with its other files, as the session does (LANGUAGE
         * §7): the graph of a document with \\include reads the composed result. */
        const char *main = NULL;
        const char *own = NULL;
        litryn_live_book_paths(s->live, &main, &own);
        litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
        if (r == LITRYN_OK)
        {
            r = litryn_library_book_compose(s->allocator, source, syntax, id, authored,
                                            litryn_live_libraries(s->live), main, own, &book,
                                            &composed);
        }
        /* The proposal's Lua runs only when the grant covers its own Lua bytes. */
        unsigned char lua[32];
        if (r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY)
        {
            r = litryn_live_lua_digest(s->allocator, source, authored,
                                       litryn_live_libraries(s->live), lua, NULL);
        }
        if (r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY)
        {
            r = litryn_preview_graph(
                s->allocator, source, id, book.authored ? book.authored : authored, NULL,
                litryn_live_libraries(s->live), litryn_live_trusts(s->live, lua), &graph);
        }
        litryn_publishing_report_destroy(&composed);
        /* A proposal leaving out more of the document than it does now does not resolve: it adds
         * a problem (LANGUAGE "Problems and their stand-ins"). */
        litryn_publishing_view view = {0};
        *resolves = r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY &&
                    graph.outcome == LITRYN_PUBLISHING_READY &&
                    litryn_publishing_get(graph.result, &view) == LITRYN_OK &&
                    view.problem_count <= litryn_live_graph_problem_count(s->live);
        litryn_publishing_hint hint =
            composed.outcome != LITRYN_PUBLISHING_READY ? composed.hint : graph.hint;
        for (size_t i = 0; hint == LITRYN_PUBLISHING_HINT_NONE && i < view.problem_count; i++)
        {
            hint = view.problems[i].hint;
        }
        if (problem && r == LITRYN_OK && !*resolves && hint != LITRYN_PUBLISHING_HINT_NONE)
        {
            *problem = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint;
        }
    }
    litryn_publishing_report_destroy(&graph);
    litryn_library_book_destroy(&book);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_vector_destroy(&proposed);
    return r;
}

static litryn_result proposal_resolves(litryn_editor_session *s, const litryn_source_edit *edit,
                                       bool *resolves, unsigned *problem)
{
    return proposal_edits_resolve(s, edit, 1, resolves, problem);
}

/* Font files added from this computer or a file (LANGUAGE "Fonts"): c->text holds each face to
 * declare, NUL after each, as its held file's project path, and for a face of a collection `#` and
 * its index; each becomes one \\font as its face describes itself (litryn_font_file_describe), in
 * order, in one edit sized to them. A path the bank lacks, or a face the file does not describe,
 * refuses the whole. */
static litryn_result font_add_edit(litryn_editor_session *s, const litryn_editor_command *c,
                                   const litryn_publishing *graph, litryn_source_id id,
                                   char **bytes, size_t *capacity, litryn_source_edit *out)
{
    const char *text = c->text;
    size_t count = 0;
    for (size_t at = 0; at < c->length; ++at)
    {
        count += text[at] == 0;
    }
    if (!count || !c->length || text[c->length - 1] != 0 ||
        count > SIZE_MAX / sizeof(litryn_font_file_face) / 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_file_face *read = NULL;
    litryn_publishing_new_face *faces = NULL;
    litryn_result r = litryn_allocate(s->allocator, count * sizeof(*read),
                                      _Alignof(litryn_font_file_face), (void **)&read);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, count * sizeof(*faces),
                            _Alignof(litryn_publishing_new_face), (void **)&faces);
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* Each face's path without its index, NUL-terminated in a copy of the text. */
    char *paths = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, c->length, 1, (void **)&paths);
    }
    if (r == LITRYN_OK)
    {
        memcpy(paths, text, c->length);
    }
    char *path = paths;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t length = strlen(path);
        char *mark = memchr(path, '#', length);
        unsigned long index = 0;
        if (mark)
        {
            /* One to five digits, at most 65535. */
            const char *digit = mark + 1;
            r = *digit ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            for (; r == LITRYN_OK && *digit; ++digit)
            {
                index = index * 10 + (unsigned long)(*digit - '0');
                r = *digit >= '0' && *digit <= '9' && index <= 65535
                        ? LITRYN_OK
                        : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *mark = 0;
        }
        litryn_library_asset file;
        if (r != LITRYN_OK || !length || !litryn_library_bank_asset(bank, path, &file) ||
            !litryn_font_file_describe(file.bytes, file.length, index, &read[i]))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        faces[i] = (litryn_publishing_new_face){.path = path,
                                                .weight = read[i].weight,
                                                .width = read[i].width,
                                                .italic = read[i].italic,
                                                .index = (litryn_u32)index};
        path += length + 1;
    }
    /* Each face's family, NUL-terminated, in one block. */
    size_t names = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = read[i].family_length >= SIZE_MAX - names ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
        names += r == LITRYN_OK ? read[i].family_length + 1 : 0;
    }
    char *families = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, names, 1, (void **)&families);
    }
    for (size_t i = 0, at = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_font_file_family(&read[i], families + at);
        faces[i].family = families + at;
        at += read[i].family_length + 1;
    }
    /* Each line holds its family and path, each escaped at most twice as long, and at most its
     * three fields. */
    size_t needed = 64;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t family = read[i].family_length, named = strlen(faces[i].path);
        r = family > SIZE_MAX / 8 || named > SIZE_MAX / 8 ||
                    2 * (family + named) + 128 > SIZE_MAX - needed
                ? LITRYN_ERROR_OVERFLOW
                : LITRYN_OK;
        needed += r == LITRYN_OK ? 2 * (family + named) + 128 : 0;
    }
    if (r == LITRYN_OK && needed > *capacity)
    {
        char *grown = NULL;
        r = litryn_allocate(s->allocator, needed, 1, (void **)&grown);
        if (r == LITRYN_OK)
        {
            *bytes = grown;
            *capacity = needed;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_font_add(graph, litryn_live_source(s->live), id, c->revision, faces,
                                       count, *bytes, *capacity, out);
    }
    litryn_deallocate(s->allocator, families, families ? names : 0, 1);
    litryn_deallocate(s->allocator, paths, paths ? c->length : 0, 1);
    litryn_deallocate(s->allocator, faces, faces ? count * sizeof(*faces) : 0,
                      _Alignof(litryn_publishing_new_face));
    litryn_deallocate(s->allocator, read, read ? count * sizeof(*read) : 0,
                      _Alignof(litryn_font_file_face));
    return r;
}

/* Change a shared definition, or fix one field that reads one: one edit, one Undo step. */
static litryn_result value_command(litryn_editor_session *s, const litryn_editor_command *c,
                                   litryn_editor_receipt *receipt)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char fixed[1024];
    char *bytes = fixed;
    size_t capacity = sizeof(fixed);
    /* A shared value's expression and its names have no length ceiling (DEVELOPMENT "No
     * artificial limits"): its edit is sized to them; a placed use's, to its inputs with a
     * separator each and its indent. */
    const size_t spelled = c->kind == LITRYN_EDITOR_USE_PLACE ? 2 : 1;
    const bool named = c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_USE_INPUT ||
                       c->kind == LITRYN_EDITOR_USE_PLACE;
    const size_t names = named ? strlen(c->style) + strlen(c->input) : 0;
    if (r == LITRYN_OK && named &&
        (c->length > (sizeof(fixed) - 128) / spelled ||
         names > sizeof(fixed) - 128 - c->length * spelled))
    {
        if (c->length > (SIZE_MAX / 2 - 128) / spelled || names > SIZE_MAX / 2)
        {
            r = LITRYN_ERROR_OVERFLOW;
        }
        else
        {
            capacity = c->length * spelled + names + 128;
            r = litryn_allocate(s->allocator, capacity, 1, (void **)&bytes);
            if (r != LITRYN_OK)
            {
                bytes = fixed;
                capacity = sizeof(fixed);
            }
        }
    }
    litryn_source_edit edits[16] = {{0}};
    size_t edit_count = 1;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FONT_ADD)
    {
        r = font_add_edit(s, c, report.result, view.source_id, &bytes, &capacity, &edits[0]);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_VALUE_SET)
    {
        r = litryn_publishing_value_set(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style, c->text, c->length, bytes, capacity,
                                        &edits[0]);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        /* One input of one use (LANGUAGE §3): its value replaced, written or removed. */
        r = litryn_publishing_use_input(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style, c->input, c->text, c->length, bytes,
                                        capacity, &edits[0], c->compact_source);
        edit_count = edits[0].delete_length || edits[0].insert_length ? 1 : 0;
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        /* A use placed on a page (LANGUAGE §3), with the inputs it gives. */
        r = litryn_publishing_use_place(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->input, c->style, c->text, c->length, bytes,
                                        capacity, &edits[0], c->compact_source);
    }
    else if (r == LITRYN_OK)
    {
        /* Each start, ascending: one Undo step for every field a gesture would have moved. */
        const size_t count = c->length / 8;
        if (!count || c->length % 8 || count > 16 || sizeof(fixed) / 16 < 64)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t f = 0; r == LITRYN_OK && f < count; ++f)
        {
            litryn_u64 start = 0;
            for (size_t i = 0; i < 8; ++i)
            {
                start = start << 8 | ((const unsigned char *)c->text)[f * 8 + i];
            }
            r = start <= SIZE_MAX &&
                        (!f || start > edits[f - 1].start + edits[f - 1].delete_length - 1)
                    ? litryn_publishing_value_fix(report.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, (size_t)start,
                                                  bytes + f * 64, 64, &edits[f])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            edit_count = f + 1;
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK && c->kind != LITRYN_EDITOR_VALUE_FIX && edit_count)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = proposal_resolves(s, &edits[0], &resolves,
                              c->kind == LITRYN_EDITOR_USE_PLACE ? &problem : NULL);
        if (r == LITRYN_OK && !resolves)
        {
            /* A placed use names the problem its call has (a required input left out). */
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, edit_count,
                                         &receipt->update);
    }
    if (bytes != fixed)
    {
        litryn_deallocate(s->allocator, bytes, capacity, 1);
    }
    return r;
}

static litryn_result tree_command(litryn_editor_session *s, const litryn_editor_command *c,
                                  litryn_editor_receipt *receipt);

/* Fit once, crop and fit: the image's group, as the tree actions of the same names. */
static litryn_result image_group_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_editor_receipt *receipt)
{
    static const char *const fits[] = {"", "contain", "cover", "stretch"};
    const char *const image = c->image->id;
    litryn_publishing_tree_request request = {
        .action = c->image_operation == LITRYN_PUBLISHING_IMAGE_FIT_ONCE
                      ? LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE
                  : c->image_operation == LITRYN_PUBLISHING_IMAGE_CROP
                      ? LITRYN_PUBLISHING_TREE_IMAGE_CROP
                      : LITRYN_PUBLISHING_TREE_IMAGE_FIT,
        .ids = &image,
        .count = 1,
        .dx = c->image_window[0],
        .dy = c->image_window[1],
        .width = c->image_window[2],
        .height = c->image_window[3],
        .clear = c->image_operation == LITRYN_PUBLISHING_IMAGE_FIT &&
                 c->image_fit == LITRYN_PUBLISHING_FIT_NONE,
        .content_align = c->image_align,
        .placed = {c->image->lengths[0], c->image->lengths[1], c->image->lengths[2]}};
    request.name = fits[c->image_fit];
    litryn_editor_command tree = *c;
    tree.tree = &request;
    return tree_command(s, &tree, receipt);
}

/* One tree action: one plan, one journal entry, or a stated refusal and nothing else. */
static litryn_result tree_command(litryn_editor_session *s, const litryn_editor_command *c,
                                  litryn_editor_receipt *receipt)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    litryn_publishing_arrange_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In a book a rename reads and edits the other files' bytes too (tree_edit_origin). */
    const litryn_library_book *book = litryn_live_book(s->live);
    const size_t file_count = book ? book->count : 0;
    const litryn_source **files = NULL;
    if (r == LITRYN_OK && file_count)
    {
        r = file_count > SIZE_MAX / sizeof(*files)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(s->allocator, file_count * sizeof(*files), _Alignof(void *),
                                  (void **)&files);
    }
    for (size_t i = 0; r == LITRYN_OK && i < file_count; ++i)
    {
        files[i] = litryn_library_module_view(book->files[i].module).source;
    }
    if (r == LITRYN_OK)
    {
        litryn_publishing_tree_request request = *c->tree;
        request.compact = c->compact_source;
        request.files = files;
        request.file_count = file_count;
        r = litryn_publishing_tree_action(s->allocator, report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, &request, &plan,
                                          &receipt->tree_refusal);
    }
    if (files)
    {
        litryn_deallocate(s->allocator, files, file_count * sizeof(*files), _Alignof(void *));
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = apply_with_files(s, c->revision, plan.edits.data, plan.edits.length,
                             plan.file_edits.data, plan.file_entries.data, plan.file_edits.length,
                             true, &receipt->update);
    }
    litryn_publishing_arrange_plan_destroy(&plan);
    return r;
}

static litryn_result frame_record_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The names the edit spells, each as many as twice, beside its fixed text. */
    size_t names = c->length;
    if (c->frame_create)
    {
        const char *const ids[] = {c->frame_create->id, c->frame_create->page,
                                   c->frame_create->story, c->frame_create->after};
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            names += ids[i] ? strlen(ids[i]) : 0;
        }
    }
    r = r == LITRYN_OK && names > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? edit_room(&room, 2 * names, 4096, &bytes, &capacity) : r;
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO))
    {
        r = c->kind == LITRYN_EDITOR_FRAME_AUTO
                ? litryn_publishing_create_frame_auto(report.result, litryn_live_source(s->live),
                                                      view.source_id, c->revision, c->frame_create,
                                                      bytes, capacity, &plan, c->compact_source)
                : litryn_publishing_create_frame(report.result, litryn_live_source(s->live),
                                                 view.source_id, c->revision, c->frame_create,
                                                 bytes, capacity, &plan, c->compact_source);
    }
    else if (r == LITRYN_OK)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = text_name(&id, c);
        r = r != LITRYN_OK ? r
            : c->kind == LITRYN_EDITOR_FRAME_PROPERTIES
                ? litryn_publishing_frame_properties(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->frame_columns, c->frame_balance, bytes, capacity, &plan)
                : litryn_publishing_create_page(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, id.bytes, bytes,
                                                capacity, &plan, c->compact_source);
        litryn_spelling_destroy(&id);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

static bool session_authorized(const litryn_editor_session *s);

litryn_result litryn_editor_session_frame_fit(litryn_editor_session *s, litryn_u64 revision,
                                              litryn_frame_fit_action action, const char *frame,
                                              bool compact, litryn_frame_fit_plan *out)
{
    if (!s || !frame || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        const litryn_frame_fit_request q = {.live = s->live,
                                            .graph = report.result,
                                            .bytes = s->bytes,
                                            .length = s->length,
                                            .revision = revision,
                                            .action = action,
                                            .frame = frame,
                                            .compact = compact,
                                            .authorized = session_authorized(s),
                                            .allocator = s->allocator};
        r = litryn_frame_fit_measure(&q, out);
    }
    litryn_publishing_report_destroy(&report);
    return r;
}

/* The measured inputs must still be the current ones; nothing is recomputed here. */
static bool fit_plan_current(litryn_editor_session *s, const litryn_frame_fit_plan *plan)
{
    return plan->binding.revision == litryn_live_get(s->live).revision &&
           plan->binding.authorized == session_authorized(s) &&
           plan->binding.resource_count == litryn_live_resource_count(s->live) &&
           plan->measured.length == s->length &&
           (!s->length || !memcmp(plan->measured.data, s->bytes, s->length));
}

static litryn_result fit_refusal(litryn_frame_fit_outcome outcome)
{
    return outcome == LITRYN_FRAME_FIT_PAGE_BOUND || outcome == LITRYN_FRAME_FIT_PAGE_CEILING ||
                   outcome == LITRYN_FRAME_FIT_WORK
               ? LITRYN_ERROR_LIMIT
           : outcome == LITRYN_FRAME_FIT_STALE ? LITRYN_ERROR_REVISION_MISMATCH
                                               : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result frame_fit_command(litryn_editor_session *s, const litryn_editor_command *c,
                                       litryn_editor_receipt *receipt)
{
    litryn_frame_fit_plan measured = {0};
    const litryn_frame_fit_plan *plan = c->fit_plan;
    litryn_result r = LITRYN_OK;
    if (!plan)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = text_name(&id, c);
        r = r == LITRYN_OK
                ? litryn_editor_session_frame_fit(s, c->revision,
                                                  (litryn_frame_fit_action)c->composition_value,
                                                  id.bytes, c->compact_source, &measured)
                : r;
        litryn_spelling_destroy(&id);
        plan = &measured;
    }
    if (r == LITRYN_OK)
    {
        receipt->fit_outcome = plan->outcome;
        receipt->fit_added = plan->added;
        receipt->fit_probes = plan->probes;
        if (!fit_plan_current(s, plan))
        {
            receipt->fit_outcome = LITRYN_FRAME_FIT_STALE;
            r = fit_refusal(LITRYN_FRAME_FIT_STALE);
        }
        else if (plan->outcome != LITRYN_FRAME_FIT_READY &&
                 plan->outcome != LITRYN_FRAME_FIT_UNCHANGED)
        {
            r = fit_refusal(plan->outcome);
        }
        else if (plan->edits.length)
        {
            const litryn_live_state state = litryn_live_get(s->live);
            r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan->edits.data,
                                             plan->edits.length, &receipt->update);
        }
    }
    litryn_frame_fit_plan_destroy(&measured);
    return r;
}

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
    r = c->reveal_component ? litryn_live_reveal_component(s->live, c->target, &source)
                            : litryn_live_reveal(s->live, selected, &source, &result.reveal);
    /* The source widget supplies a position, not a native affinity. Prefer
     * BEFORE_NEXT; at a Text end only AFTER_PREVIOUS may have an exact stop.
     * Each query still requires one unique current source/affinity placement. */
    if (r == LITRYN_ERROR_INVALID_ARGUMENT && !c->format_visual && !c->reveal_component &&
        c->from == c->to)
    {
        selected.source.start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        selected.source.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        r = litryn_live_reveal(s->live, selected, &source, &result.reveal);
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

/* One option of the \\list round the paragraph (LITRYN_EDITOR_PARAGRAPH_FIELDS writing 4): its
 * marker, marker gap or numbering written as given, or removed; the edited source must still
 * form a graph. One edit, one Undo step; the same value changes nothing. The selection stays on
 * the same text: the list's header comes before its items. */
/* Whether `text` is a numbered element's own option as the semantic index reads it (LANGUAGE §8):
 * `numbering:` a name or a format string, `start:` a whole number from 1 of at most seven digits,
 * `style:` a style's name, a library's as `library.name` (LANGUAGE §6), whose declaration the
 * edited source's graph then finds. An empty value removes the option. */
static bool counted_value(unsigned option, const char *text, size_t length)
{
    if (!length)
    {
        return true;
    }
    if (option >= 2)
    {
        bool start = true; /* Each part of the name starts with a letter. */
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned char c = (unsigned char)text[i];
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (c == '.' ? start || i + 1 == length
                         : !letter && (start || !((c >= '0' && c <= '9') || c == '-' || c == '_')))
            {
                return false;
            }
            start = c == '.';
        }
        return true;
    }
    litryn_semantic_numbering numbering;
    if (option == 0)
    {
        return length >= 2 && text[0] == '"' && text[length - 1] == '"'
                   ? !memchr(text + 1, '\\', length - 2) &&
                         litryn_semantic_numbering_read(text + 1, length - 2, true, &numbering)
                   : litryn_semantic_numbering_read(text, length, false, &numbering);
    }
    if (length > 7 || text[0] == '0')
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        if (text[i] < '0' || text[i] > '9')
        {
            return false;
        }
    }
    return true;
}

static litryn_result counted_entry(litryn_editor_session *, litryn_live_edit_target,
                                   litryn_publishing_report *, litryn_publishing_view *,
                                   litryn_source_id *, litryn_authored_handle *,
                                   const litryn_semantic_entry **);
static const char *counted_kind(const litryn_semantic_entry *, unsigned *, unsigned *);

/* An option of the kind of the numbered element round the paragraph, in the kind's `for:` style
 * or a new one (litryn_publishing_counter_style): planned into `room`, which the caller
 * initialized, however long the value and the kind. */
static litryn_result counted_kind_edit(litryn_editor_session *s, const litryn_editor_command *c,
                                       litryn_spelling *room, litryn_source_edit *edit)
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view = {0};
    litryn_source_id id = {0};
    litryn_authored_handle counted = litryn_authored_handle_null();
    const litryn_semantic_entry *entry = NULL;
    litryn_result r = counted_entry(s, c->target, &graph, &view, &id, &counted, &entry);
    if (r == LITRYN_OK && !entry)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The paragraph stands in no numbered element. */
    }
    /* A caption's `label-separator:` (field 4) is its `for: \\caption` style's. */
    litryn_authored_handle caption = litryn_authored_handle_null();
    if (r == LITRYN_OK && c->frame_columns == 4)
    {
        r = litryn_live_paragraph_caption(s->live, c->target, &id, &caption);
        r = r == LITRYN_OK && !litryn_authored_handle_is_valid(caption)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
    }
    if (r == LITRYN_OK)
    {
        unsigned command = 0, level = 0;
        const char *kind = counted_kind(entry, &command, &level);
        if (c->frame_columns == 4)
        {
            command = 8;
            level = 0;
            kind = NULL;
        }
        /* Each byte of the value written at most twice (escaped), beside the kind's name. */
        const size_t named = kind ? strlen(kind) : 0;
        char *bytes = NULL;
        size_t capacity = 0;
        r = c->length > SIZE_MAX / 4 || named > SIZE_MAX / 4
                ? LITRYN_ERROR_OVERFLOW
                : edit_room(room, 2 * c->length + named, 512, &bytes, &capacity);
        r = r == LITRYN_OK
                ? litryn_publishing_counter_style(graph.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, command, level, kind,
                                                  c->frame_columns, (const char *)c->text,
                                                  c->length, bytes, capacity, edit)
                : r;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* Whether the graph of `revision` declares a style named `name` (a library's as `library.name`):
 * a name no style has is a problem at the element, never written by the editor. */
static litryn_result style_declared(litryn_editor_session *s, litryn_u64 revision, const char *name,
                                    size_t length)
{
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    bool found = false;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !found; ++i)
    {
        found = strlen(view.styles[i].id) == length && !memcmp(view.styles[i].id, name, length);
    }
    litryn_publishing_report_destroy(&report);
    return r == LITRYN_OK && !found ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

static litryn_result owner_field_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_editor_receipt *receipt)
{
    static const char *const lists[] = {"marker", "marker-gap", "numbering", "label-style"};
    static const char *const counted[] = {"numbering", "start", "style", "label-style"};
    const bool list = c->frame_fields == 4;
    litryn_source_id id = {0};
    litryn_authored_handle owner = litryn_authored_handle_null();
    litryn_vector bytes = {0};
    litryn_spelling kind_room;
    litryn_spelling_init(&kind_room, s->allocator);
    litryn_source_edit edit = {0};
    litryn_result r =
        c->frame_fields == 6 ? counted_kind_edit(s, c, &kind_room, &edit)
        : c->frame_columns >= 4u ||
                (!list && !counted_value(c->frame_columns, c->text, c->length)) ||
                (list && c->frame_columns == 3 && !counted_value(3, c->text, c->length))
            ? LITRYN_ERROR_INVALID_ARGUMENT
        : list ? litryn_live_paragraph_list(s->live, c->target, &id, &owner)
               : litryn_live_paragraph_counted(s->live, c->target, &id, &owner);
    if (r == LITRYN_OK && c->frame_fields != 6 && !litryn_authored_handle_is_valid(owner))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The paragraph stands in no such element. */
    }
    /* A style's name, written only when a style has it: the element's, or its label's. */
    if (r == LITRYN_OK && c->frame_fields != 6 && c->frame_columns >= (list ? 3u : 2u) && c->length)
    {
        r = style_declared(s, c->revision, c->text, c->length);
    }
    if (r == LITRYN_OK && c->frame_fields != 6)
    {
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK && c->frame_fields != 6)
    {
        const litryn_option_change change = {
            .name = list ? lists[c->frame_columns] : counted[c->frame_columns],
            .spelling = c->length ? (const unsigned char *)c->text : NULL,
            .length = c->length};
        r = litryn_options_plan(s->allocator, litryn_live_source(s->live), id, c->revision,
                                litryn_live_authored(s->live), owner, NULL, &change, 1, &bytes,
                                &edit);
    }
    const bool changes = edit.delete_length || edit.insert_length;
    if (r == LITRYN_OK && changes)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = proposal_resolves(s, &edit, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            /* The problem the graph names (a style setting nothing the element takes), else
             * an invalid value. */
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && changes)
    {
        r = litryn_live_config_apply_edits(s->live, c->revision, &edit, 1,
                                           c->format_visual ? &c->target : NULL, &receipt->update);
    }
    litryn_vector_destroy(&bytes);
    litryn_spelling_destroy(&kind_room);
    return r;
}

/* Whether `b` is an ASCII letter or digit. */
static bool alphanumeric(char b)
{
    return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9');
}

/* Whether `b` is one of `set`'s bytes; NUL never is. */
static bool one_of(char b, const char *set)
{
    return b && strchr(set, b);
}

/* Whether `bytes` are an expression an option may be written as: names, numbers with their
 * units, arithmetic and balanced parentheses, nothing that could end the option's argument. */
static bool bound_expression(const char *bytes, size_t length)
{
    size_t depth = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const char b = bytes[i];
        if (b == '(')
        {
            ++depth;
        }
        else if (b == ')' ? !depth-- : !alphanumeric(b) && !one_of(b, "_.-+*/% "))
        {
            return false;
        }
    }
    return !depth;
}

/* Whether the expression `bytes` reads the shared value named `id`: a name standing alone, not
 * a number's unit (`12pt`), a record's field (`.width`) or part of a longer name. */
static bool bound_reads(const char *bytes, size_t length, const char *id)
{
    const size_t n = strlen(id);
    for (size_t i = 0; i + n <= length; ++i)
    {
        const bool before = i && (alphanumeric(bytes[i - 1]) || one_of(bytes[i - 1], "_.-"));
        const bool after =
            i + n < length && (alphanumeric(bytes[i + n]) || one_of(bytes[i + n], "_-"));
        if (!before && !after && !memcmp(bytes + i, id, n))
        {
            return true;
        }
    }
    return false;
}

/* A field bound to a shared value (LITRYN_EDITOR_PARAGRAPH_FIELDS writing 7): c->text is the
 * option's name, `:`, and an expression reading at least one value a `\\let` declares (`gutter`,
 * `gutter * 2`), which the option is then written as; the name is copied to `name` and the
 * expression to `spelling`; `name`, which the caller initialized, holds the name whole. Whether
 * the field takes what it gives, the planned commitment's own check decides (a colour where a
 * length belongs is a problem, and a plan adding one is refused). */
static litryn_result bound_field(litryn_editor_session *s, const litryn_editor_command *c,
                                 litryn_spelling *name, litryn_spelling *spelling)
{
    const char *bytes = (const char *)c->text;
    const char *colon = memchr(bytes, ':', c->length);
    const size_t named = colon ? (size_t)(colon - bytes) : 0;
    const size_t read = colon ? c->length - named - 1 : 0;
    if (!named || memchr(bytes, 0, named) || !read || memchr(colon + 1, 0, read) ||
        !bound_expression(colon + 1, read))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = litryn_spelling_append(name, bytes, named);
    r = r == LITRYN_OK ? litryn_spelling_append(spelling, colon + 1, read) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_publishing_report report = {0};
    r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool reads = false;
    for (size_t i = 0; r == LITRYN_OK && !reads && i < view.value_count; ++i)
    {
        reads = bound_reads(spelling->bytes, read, view.values[i].id);
    }
    litryn_publishing_report_destroy(&report);
    return r == LITRYN_OK && !reads ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

/* A bound field's proposal (litryn_live_paragraph_fields admits): the session, and the problem a
 * refused one names. */
typedef struct bound_check
{
    litryn_editor_session *session;
    unsigned problem;
    bool refused;
} bound_check;

/* Whether a bound field's planned edits leave a graph: an expression giving a kind its option
 * does not take is refused, nothing written. */
static litryn_result bound_admits(void *context, const litryn_source_edit *edits, size_t count,
                                  bool *admitted)
{
    bound_check *check = context;
    const litryn_result r =
        proposal_edits_resolve(check->session, edits, count, admitted, &check->problem);
    check->refused = r == LITRYN_OK && !*admitted;
    return r;
}

/* A `protrusion-amounts` list spelled from c->text, the editor's entries
 * (litryn_protrusion_amounts_spell), appended; none refuses. */
static litryn_result amounts_spelling(litryn_editor_session *s, const litryn_editor_command *c,
                                      litryn_spelling *out)
{
    litryn_vector list;
    litryn_result r = litryn_vector_init(&list, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_protrusion_amounts_spell(c->text, c->length, &list) : r;
    r = r == LITRYN_OK && !list.length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    r = r == LITRYN_OK ? litryn_spelling_append(out, list.data, list.length) : r;
    litryn_vector_destroy(&list);
    return r;
}

/* A paragraph value's spelling (litryn_publishing_paragraph_spelling), appended. */
static litryn_result paragraph_spelling(const litryn_publishing *graph,
                                        const litryn_editor_command *c, litryn_spelling *out)
{
    char spelled[64] = {0};
    const litryn_result r = litryn_publishing_paragraph_spelling(
        graph, c->paragraph_field, c->paragraph_length, c->paragraph_choice, spelled);
    return r == LITRYN_OK ? litryn_spelling_add(out, spelled) : r;
}

/* A paragraph's own fields (LITRYN_EDITOR_PARAGRAPH_FIELDS): a SET's value spelled and checked
 * as a style's would be, then the change planned and committed as one edit. */
static litryn_result
paragraph_fields_command(litryn_editor_session *s, const litryn_editor_command *c,
                         litryn_live_format_selection selection, litryn_live_format_info *info,
                         litryn_live_update *update, litryn_authored_edit_post_selection *post,
                         unsigned *problem)
{
    litryn_live_paragraph_fields fields = {
        .action = (litryn_live_paragraph_action)c->furniture_field, .compact = c->compact_source};
    /* The value written, whole however long; a box option's value and its spelling, a paint's
     * name among them. */
    litryn_spelling spelling, value, box;
    litryn_spelling_init(&spelling, s->allocator);
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&box, s->allocator);
    /* A bound field's option name, whole. */
    litryn_spelling name;
    litryn_spelling_init(&name, s->allocator);
    bound_check check = {.session = s};
    litryn_result r = LITRYN_OK;
    if (fields.action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE)
    {
        fields.style = c->style;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 7)
    {
        r = bound_field(s, c, &name, &spelling);
        fields.name = name.bytes;
        fields.admits = bound_admits;
        fields.context = &check;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 8)
    {
        /* A `protrusion-amounts` list from the editor's entries, checked by the graph as a bound
         * field is. */
        fields.name = "protrusion-amounts";
        r = amounts_spelling(s, c, &spelling);
        fields.admits = bound_admits;
        fields.context = &check;
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET && c->frame_fields == 1)
    {
        fields.name = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)c->property.field);
        r = !fields.name          ? LITRYN_ERROR_INVALID_ARGUMENT
            : c->property.inherit ? LITRYN_OK
                                  : litryn_publishing_property_spelling(c->property, &spelling);
    }
    else if (fields.action == LITRYN_LIVE_PARAGRAPH_SET)
    {
        litryn_publishing_report report = {0};
        r = litryn_editor_session_publishing(s, c->revision, &report);
        if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && c->frame_fields == 2)
        {
            fields.name = litryn_publishing_paragraph_field_name(c->paragraph_field);
            /* A first line's style is a style's name, the command's style. */
            r = !fields.name || c->paragraph_inherit
                    ? (fields.name ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT)
                : c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                    ? litryn_publishing_first_line_spelling(report.result, c->style, &box)
                    : paragraph_spelling(report.result, c, &spelling);
            /* A style that sets what a first line cannot take names that problem. */
            *problem =
                r != LITRYN_OK && fields.name && !c->paragraph_inherit &&
                        c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                    ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FIRST_LINE_STYLE
                    : 0;
        }
        else if (r == LITRYN_OK && c->frame_columns >= 4)
        {
            /* A part of its box's stroke: 4 the stroke's paint, 5 its width, 6 and 7 the top
             * edge's, 8 and 9 the bottom edge's (litryn_publishing_scope_box_edit's fields 1, 2,
             * 4, 8, 6 and 10); a paint by name or `none`, a width in points. */
            static const unsigned parts[] = {1, 2, 4, 8, 6, 10};
            fields.box = parts[c->frame_columns - 4];
            fields.name = "stroke";
            /* The paint's name or the width, written as typed, whole; a paint is checked as a
             * fill's would be. */
            r = text_name(&box, c);
            const char *typed = box.bytes;
            const bool width = fields.box == 2 || fields.box >= 8;
            bool digits = c->length != 0;
            for (size_t i = 0; r == LITRYN_OK && i < c->length; ++i)
            {
                digits = digits && ((typed[i] >= '0' && typed[i] <= '9') ||
                                    (typed[i] == '.' && i && i + 1 < c->length));
            }
            const char *named = NULL;
            if (r == LITRYN_OK)
            {
                r = !c->length ? LITRYN_ERROR_INVALID_ARGUMENT
                    : width
                        ? (digits ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT)
                        : litryn_publishing_box_spelling(report.result, 0, typed, &named, &value);
            }
            if (r != LITRYN_OK && !width && c->length)
            {
                *problem = fill_problem(report.result, true, typed);
            }
        }
        else if (r == LITRYN_OK)
        {
            r = text_name(&value, c);
            r = r == LITRYN_OK ? litryn_publishing_box_spelling(report.result, c->frame_columns,
                                                                value.bytes, &fields.name, &box)
                               : r;
            if (r != LITRYN_OK)
            {
                *problem = fill_problem(report.result, c->frame_columns == 0, value.bytes);
            }
        }
        litryn_publishing_report_destroy(&report);
    }
    if (r == LITRYN_OK)
    {
        const litryn_spelling *text = box.length ? &box : &spelling;
        fields.spelling = text->length ? (const unsigned char *)text->bytes : NULL;
        fields.length = text->length;
        r = litryn_live_paragraph_fields_apply(s->live, selection, &fields, info, update, post);
    }
    litryn_spelling_destroy(&name);
    litryn_spelling_destroy(&box);
    litryn_spelling_destroy(&value);
    litryn_spelling_destroy(&spelling);
    if (r == LITRYN_OK && check.refused)
    {
        /* The problem the graph names (a value of another kind than the option takes). */
        *problem = check.problem;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return r;
}

static litryn_result format_command(litryn_editor_session *s, const litryn_editor_command *c,
                                    bool apply, litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection = {.visual = c->format_visual, .target = c->target};
    litryn_result r = LITRYN_OK;
    if (!c->format_visual)
    {
        size_t from = 0;
        size_t to = 0;
        selection.target.epoch = litryn_live_get(s->live).epoch;
        selection.target.revision = c->revision;
        r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &from);
        if (r == LITRYN_OK)
        {
            r = litryn_source_projection_to_byte(s->projection, c->revision, c->to, &to);
        }
        if (r == LITRYN_OK && from > to)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        selection.source = (litryn_authored_edit_selection){from, to >= from ? to - from : 0,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    }
    litryn_authored_edit_post_selection post = {0};
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION && c->format_visual &&
        !c->composition_inherit)
    {
        litryn_live_composition_state now;
        r = litryn_live_paragraph_settings(s->live, c->target, &now);
        if (r == LITRYN_OK && !composition_admits(&now.resolution, c->composition_field,
                                                  c->composition_amount, false))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* An option of the list or numbered element round the paragraph, written on it, or of that
     * element's kind, written in its `for:` style. */
    const bool list =
        c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS && c->frame_fields >= 4 && c->frame_fields <= 6;
    if (r == LITRYN_OK && list)
    {
        r = owner_field_command(s, c, receipt);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        r = paragraph_fields_command(s, c, selection, &receipt->format, &receipt->update, &post,
                                     &receipt->refusal_problem);
    }
    else if (r == LITRYN_OK)
    {
        r = c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION
                ? litryn_live_paragraph_composition(
                      s->live, selection,
                      (litryn_live_composition_change){c->composition_field, c->composition_amount,
                                                       c->composition_inherit},
                      &receipt->format, &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE
                ? litryn_live_paragraph_style(s->live, selection, c->style, &receipt->format,
                                              &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_TEXT_STYLE
                ? litryn_live_named_style(s->live, selection, c->style, &receipt->format,
                                          &receipt->update, &post)
                : litryn_live_format(s->live, selection, c->wrapper, apply, c->wrapper_state,
                                     &receipt->format, &receipt->update, &post);
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS) &&
        !list && !receipt->format.set_on)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && post.source_id.value &&
        post.revision == litryn_live_get(s->live).revision)
    {
        /* Projection was reserved by the commit participant. These allocation-free
         * exact queries only publish a bookmark; failure never changes commitment. */
        size_t from = 0;
        size_t to = 0;
        if (litryn_source_projection_to_utf16(s->projection, post.revision, post.start, &from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, post.revision,
                                              post.start + post.length, &to) == LITRYN_OK)
        {
            receipt->has_selection = true;
            receipt->selection_from = from;
            receipt->selection_to = to;
        }
    }
    return r;
}

static litryn_result settings_origin(const litryn_authored_result *authored,
                                     litryn_authored_handle node, litryn_authored_origin_role role,
                                     litryn_authored_origin *out);

/* The document's settings live in its style, the `\\document` call's own properties over the
 * style its `style:` names, read through the publishing graph. Configuration authority is
 * reacquired independently of visual Text authority. */
typedef struct document_settings
{
    litryn_document_config config;
    litryn_composition_resolution resolution;
    litryn_publishing_report graph; /* Owned; released by document_release. */
    litryn_publishing_view view;
    const litryn_publishing_style *style; /* NULL without a `\\document` call. */
    litryn_source_id id;
} document_settings;

static void document_release(document_settings *d)
{
    litryn_publishing_report_destroy(&d->graph);
    d->graph.result = NULL;
}

static litryn_result document_acquire(litryn_editor_session *s, litryn_u64 revision,
                                      document_settings *d)
{
    *d = (document_settings){0};
    litryn_result r = litryn_live_frontend_prepare(s->live);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The graph first: building it may compose the book afresh, so the result read after it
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
        document_release(d);
    }
    return r;
}

static litryn_result language_acquire(litryn_editor_session *s, const document_settings *d,
                                      litryn_document_language *out)
{
    litryn_flow_budget budget = {.max_visits = SIZE_MAX, .max_bytes = SIZE_MAX};
    return litryn_document_language_resolve(
        s->allocator, litryn_live_source(s->live), d->id, litryn_live_authored(s->live), &d->config,
        d->graph.outcome == LITRYN_PUBLISHING_READY ? d->graph.result : NULL, &budget, out);
}

/* The document's style is its `\\document` call, written without options: it takes them as a new
 * list rather than through the planners, which read one. */
static bool document_bare(const document_settings *d)
{
    return d->style && !strcmp(d->style->id, LITRYN_PUBLISHING_DOCUMENT_STYLE) &&
           !d->style->whole.length;
}

/* The edits that give the document's style the flat `options` (source text such as
 * `language: "da"` or `align: justify, hyphenate: true`), in one transaction: written into the
 * `\\document` call, which is the document's style (LANGUAGE §6), or a new `\\document(…)` at the
 * top of the source. Another file's `\\document` is that file's to edit, so it refuses. */
static litryn_result document_options(litryn_editor_session *s, const document_settings *d,
                                      litryn_u64 revision, const char *options, char *bytes,
                                      size_t capacity, litryn_source_edit *edits, size_t *count)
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
        const size_t start = s->length >= 3 && !memcmp(s->bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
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
    if (document_bare(d))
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

litryn_result litryn_editor_session_composition(litryn_editor_session *s, litryn_u64 revision,
                                                litryn_editor_composition_state *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    document_settings d;
    litryn_result r = document_acquire(s, revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    litryn_editor_composition_state state = {.revision = revision,
                                             .spec = resolution.spec,
                                             .outcome = resolution.outcome,
                                             .specified = resolution.specified};
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        const litryn_authored_origin o = resolution.origins[i];
        if ((resolution.specified & (1u << i)) && !o.source_entry &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start, &state.from[i]) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start + o.length,
                                              &state.to[i]) == LITRYN_OK)
        {
            state.revealable |= 1u << i;
        }
    }
    r = language_acquire(s, &d, &state.language);
    document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_authored_origin language_origin = state.language.origin;
    state.language_revealable =
        state.language.present && language_origin.length &&
        litryn_source_projection_to_utf16(s->projection, revision, language_origin.start,
                                          &state.language_from) == LITRYN_OK &&
        litryn_source_projection_to_utf16(s->projection, revision,
                                          language_origin.start + language_origin.length,
                                          &state.language_to) == LITRYN_OK;
    *out = state;
    return LITRYN_OK;
}

void litryn_editor_composition_state_destroy(litryn_editor_composition_state *state)
{
    if (state)
    {
        litryn_document_language_destroy(&state->language);
    }
}

static void composition_origins(litryn_editor_session *s, litryn_u64 revision,
                                const litryn_composition_resolution *resolution,
                                litryn_editor_composition_state *state)
{
    state->revision = revision;
    state->spec = resolution->spec;
    state->outcome = resolution->outcome;
    state->specified = resolution->specified;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        state->scopes[i] = resolution->scopes[i];
        const litryn_authored_origin o = resolution->origins[i];
        /* An included file's value is no range of this source (LANGUAGE §7). */
        if ((resolution->specified & (1u << i)) && !(state->scope_mixed & (1u << i)) &&
            !o.source_entry &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start, &state->from[i]) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, o.start + o.length,
                                              &state->to[i]) == LITRYN_OK)
        {
            state->revealable |= 1u << i;
        }
    }
}

litryn_result litryn_editor_session_paragraph_settings(litryn_editor_session *s,
                                                       litryn_live_edit_target target,
                                                       litryn_editor_composition_state *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_composition_state resolved;
    litryn_result r = litryn_live_paragraph_settings(s->live, target, &resolved);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_editor_composition_state state = {.paragraphs = resolved.paragraphs,
                                             .style = resolved.style,
                                             .mixed = resolved.mixed,
                                             .scope_mixed = resolved.scope_mixed,
                                             .style_mixed = resolved.style_mixed};
    composition_origins(s, target.revision, &resolved.resolution, &state);
    state.specified = 0;
    for (size_t i = 0; i < LITRYN_COMPOSITION_FIELD_COUNT; ++i)
    {
        if (resolved.resolution.scopes[i] == LITRYN_COMPOSITION_LOCAL_SCOPE)
        {
            state.specified |= 1u << i;
        }
    }
    *out = state;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_style_settings(litryn_editor_session *s, litryn_u64 revision,
                                                   const char *style,
                                                   litryn_editor_composition_state *out)
{
    if (!s || !out || !style)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &graph);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(litryn_live_authored(s->live), 0, &entry);
    }
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_resolution resolved;
    litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
    /* The document's style before there is a `\\document` is the document's defaults. */
    const bool unwritten =
        r == LITRYN_OK && !strcmp(style, LITRYN_PUBLISHING_DOCUMENT_STYLE) &&
        (view.document_style == SIZE_MAX || strcmp(view.styles[view.document_style].id, style));
    if (r == LITRYN_OK)
    {
        r = litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live), entry.id,
                                             litryn_live_authored(s->live), &budget, graph.result,
                                             SIZE_MAX, unwritten ? NULL : style,
                                             litryn_authored_handle_null(), &resolved);
    }
    if (r == LITRYN_OK)
    {
        litryn_editor_composition_state state = {0};
        composition_origins(s, revision, &resolved, &state);
        state.specified = 0;
        for (size_t i = 0; i < view.style_count; ++i)
        {
            if (!strcmp(style, view.styles[i].id))
            {
                state.style = i + 1;
                if (litryn_authored_handle_is_valid(view.styles[i].composition))
                {
                    for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
                    {
                        if (litryn_authored_handle_equal(resolved.records[field],
                                                         view.styles[i].composition))
                        {
                            state.specified |= 1u << field;
                        }
                    }
                }
            }
        }
        *out = state;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

litryn_result litryn_editor_session_story_settings(litryn_editor_session *s, litryn_u64 revision,
                                                   const char *story,
                                                   litryn_editor_composition_state *out)
{
    if (!s || !out || !story)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &graph);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_resolution resolved;
    size_t at = SIZE_MAX;
    if (r == LITRYN_OK)
    {
        r = story_composition_resolve(s, graph.result, &view, story, &at, &resolved);
    }
    if (r == LITRYN_OK)
    {
        /* The fields its wrapper sets, and the wrapper's style as a paragraph's. */
        litryn_editor_composition_state state = {0};
        composition_origins(s, revision, &resolved, &state);
        state.specified = 0;
        for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
        {
            if (resolved.scopes[field] == LITRYN_COMPOSITION_LOCAL_SCOPE)
            {
                state.specified |= 1u << field;
            }
        }
        const char *style = scope_style(&view.stories[at]);
        for (size_t i = 0; style && i < view.style_count; ++i)
        {
            if (!strcmp(style, view.styles[i].id))
            {
                state.style = i + 1;
            }
        }
        *out = state;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

static litryn_result settings_origin(const litryn_authored_result *authored,
                                     litryn_authored_handle handle,
                                     litryn_authored_origin_role role, litryn_authored_origin *out)
{
    litryn_authored_node_info node;
    litryn_result r = litryn_authored_result_node(authored, handle, &node);
    if (r != LITRYN_OK)
    {
        return r;
    }
    bool found = false;
    for (size_t i = 0; i < node.origin_count; ++i)
    {
        litryn_authored_origin o;
        r = litryn_authored_result_origin(authored, handle, i, &o);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (o.role == role)
        {
            if (found || o.source_entry)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            found = true;
            *out = o;
        }
    }
    return found ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result language_command(litryn_editor_session *s, const litryn_editor_command *c,
                                      litryn_live_update *out)
{
    /* A tag is letters and digits in subtags joined by hyphens, of any length: held whole. */
    if (!c->length || !c->text || c->length > SIZE_MAX / 2 - 64)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *tag = NULL;
    litryn_result r = litryn_allocate(s->allocator, c->length + 1, 1, (void **)&tag);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memcpy(tag, c->text, c->length);
    tag[c->length] = 0;
    /* Room for what the planners write: the tag quoted, and the document's option list with it
     * when that list is rewritten whole. */
    const size_t capacity = 2 * c->length + 64 + s->length;
    char *bytes = NULL;
    r = !litryn_presentation_language(tag, c->length)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : litryn_allocate(s->allocator, capacity, 1, (void **)&bytes);
    document_settings d = {0};
    bool acquired = false;
    if (r == LITRYN_OK)
    {
        r = document_acquire(s, c->revision, &d);
        acquired = r == LITRYN_OK;
    }
    litryn_document_language language = {0};
    if (r == LITRYN_OK)
    {
        r = d.config.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                    litryn_live_syntax_problem_count(s->live)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : language_acquire(s, &d, &language);
    }
    if (r == LITRYN_OK && language.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool same = r == LITRYN_OK && language.present && language.length == c->length &&
                      !memcmp(language.text, tag, c->length);
    litryn_document_language_destroy(&language);
    /* The language is set on the document's style itself, over any base or library value. */
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && !same && d.style && !d.style->library && !document_bare(&d))
    {
        litryn_publishing_style_plan plan;
        const litryn_publishing_property_change change = {
            .field = LITRYN_PRESENTATION_LANGUAGE, .text = tag, .length = c->length};
        r = litryn_publishing_style_property(d.graph.result, litryn_live_source(s->live), d.id,
                                             c->revision, d.style->id, change, bytes, capacity,
                                             &plan);
        if (r == LITRYN_OK)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
    }
    else if (r == LITRYN_OK && !same)
    {
        litryn_spelling option;
        litryn_spelling_init(&option, s->allocator);
        r = litryn_spelling_add(&option, "language: \"");
        r = r == LITRYN_OK ? litryn_spelling_append(&option, tag, c->length) : r;
        r = r == LITRYN_OK ? litryn_spelling_add(&option, "\"") : r;
        r = r == LITRYN_OK
                ? document_options(s, &d, c->revision, option.bytes, bytes, capacity, edits, &count)
                : r;
        litryn_spelling_destroy(&option);
    }
    if (acquired)
    {
        document_release(&d);
    }
    if (r == LITRYN_OK && count)
    {
        r = litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                           c->format_visual ? &c->target : NULL, out);
    }
    else if (r == LITRYN_OK)
    {
        *out = (litryn_live_update){.revision = c->revision};
    }
    litryn_deallocate(s->allocator, bytes, bytes ? capacity : 0, 1);
    litryn_deallocate(s->allocator, tag, c->length + 1, 1);
    return r;
}

/* The document style's argument list with its composition-class options replaced by `options`
 * (NULL removes them), as one edit of the whole list. */
static litryn_result record_options_list(litryn_editor_session *s, const document_settings *d,
                                         const char *options, char *bytes, size_t capacity,
                                         litryn_source_edit *edit)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    const litryn_authored_origin list = d->style->whole;
    if (list.source_entry || list.start > s->length || list.length > s->length - list.start ||
        list.length < 2 || list.length >= capacity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(bytes, s->bytes + list.start, list.length);
    size_t length = list.length;
    litryn_authored_node_info call;
    litryn_result r = litryn_authored_result_node(authored, d->style->composition, &call);
    for (size_t i = call.entry_count; r == LITRYN_OK && i-- > 0;)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info target;
        r = litryn_authored_result_entry(authored, d->style->composition, i, &entry);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_node(authored, entry.target, &target);
        }
        if (r != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        litryn_authored_origin binding;
        r = settings_origin(authored, entry.target, LITRYN_AUTHORED_ORIGIN_WHOLE, &binding);
        if (r != LITRYN_OK)
        {
            break;
        }
        size_t from = binding.start - list.start, to = from + binding.length;
        size_t key = from;
        while (key < to && bytes[key] != ':' && bytes[key] != ' ')
        {
            ++key;
        }
        if (litryn_property_class_of((const unsigned char *)bytes + from, key - from) !=
            LITRYN_PROPERTY_COMPOSITION)
        {
            continue;
        }
        size_t after = to;
        while (after < length && (bytes[after] == ' ' || bytes[after] == '\t'))
        {
            ++after;
        }
        if (after < length && bytes[after] == ',')
        {
            to = after + 1;
            while (to < length && bytes[to] == ' ')
            {
                ++to;
            }
        }
        else
        {
            size_t before = from;
            while (before > 1 && (bytes[before - 1] == ' ' || bytes[before - 1] == '\t' ||
                                  bytes[before - 1] == '\r' || bytes[before - 1] == '\n'))
            {
                --before;
            }
            if (before > 1 && bytes[before - 1] == ',')
            {
                from = before - 1;
            }
        }
        for (size_t k = from; k + 1 < to; ++k)
        {
            if (bytes[k] == '-' && bytes[k + 1] == '-')
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A comment is never removed. */
            }
        }
        memmove(bytes + from, bytes + to, length - to);
        length -= to - from;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!strcmp(d->style->id, LITRYN_PUBLISHING_DOCUMENT_STYLE))
    {
        /* The `\\document` call has no subject: the options lead its list, and a list left
         * empty goes with its parentheses, a bare `\\document`. */
        const bool empty = length == 2;
        const size_t n = options ? strlen(options) : 0;
        const size_t added = !options ? 0 : empty ? n : n + 2;
        if (length + added >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (!options && empty)
        {
            length = 0;
        }
        else if (options)
        {
            memmove(bytes + 1 + added, bytes + 1, length - 1);
            memcpy(bytes + 1, options, n);
            if (!empty)
            {
                memcpy(bytes + 1 + n, ", ", 2);
            }
            length += added;
        }
    }
    else if (options)
    {
        /* After the subject: before `)` as `, options`, else after its comma as ` options,`. */
        size_t at = 1;
        while (at < length && bytes[at] != ',' && bytes[at] != ')')
        {
            ++at;
        }
        const size_t n = strlen(options);
        const bool closing = at < length && bytes[at] == ')';
        const size_t added = n + 2;
        if (at >= length || length + added >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t place = closing ? at : at + 1;
        memmove(bytes + place + added, bytes + place, length - place);
        if (closing)
        {
            memcpy(bytes + place, ", ", 2);
            memcpy(bytes + place + 2, options, n);
        }
        else
        {
            bytes[place] = ' ';
            memcpy(bytes + place + 1, options, n);
            bytes[place + 1 + n] = ',';
        }
        length += added;
    }
    *edit = (litryn_source_edit){list.start, list.length, bytes, length};
    return LITRYN_OK;
}

/* The document style's composition record from typed fields, or removed with none: one
 * transaction, one Undo step. The editor's shortcuts write their values through it. The record
 * replaces `\\document`'s own composition options, so a field it would inherit without them, from
 * the style its `style:` names or the engine's defaults, is left out. */
static litryn_result composition_record(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
    const bool given = c->composition_count != 0;
    char options[400] = {0};
    litryn_composition_spec desired = litryn_composition_defaults();
    if (given)
    {
        /* Every given field is checked as given. */
        litryn_result r = litryn_composition_options_text(
            c->composition_fields, c->composition_values, c->composition_count, true, &desired,
            options, sizeof(options));
        if (r != LITRYN_OK || c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT)
        {
            return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    document_settings d;
    litryn_result r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    litryn_composition_resolution inherited = {.outcome = LITRYN_DOCUMENT_CONFIG_RESOLVED,
                                               .spec = litryn_composition_defaults()};
    if (given && d.graph.outcome == LITRYN_PUBLISHING_READY && d.style && d.style->base != SIZE_MAX)
    {
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        const litryn_composition_spec engine = litryn_composition_defaults();
        r = litryn_composition_resolve_over(s->allocator, litryn_live_source(s->live), d.id,
                                            litryn_live_authored(s->live), &budget, d.graph.result,
                                            &engine, d.view.styles[d.style->base].id,
                                            litryn_authored_handle_null(), &inherited);
    }
    document_release(&d);
    if (r != LITRYN_OK || resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_live_syntax_problem_count(s->live))
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_composition_field fields[LITRYN_COMPOSITION_FIELD_COUNT];
    long amounts[LITRYN_COMPOSITION_FIELD_COUNT];
    const size_t kept =
        composition_changed(&inherited, c->composition_fields, c->composition_values,
                            c->composition_count, fields, amounts);
    const bool written = kept != 0;
    if (given)
    {
        /* What the document has once the record stands alone over what it inherits. */
        desired = inherited.spec;
        for (size_t i = 0; i < kept; ++i)
        {
            (void)litryn_composition_set(&desired, fields[i], amounts[i]);
        }
        options[0] = 0;
        litryn_composition_spec spec;
        r = written ? litryn_composition_options_text(fields, amounts, kept, true, &spec, options,
                                                      sizeof(options))
                    : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const litryn_composition_spec old = resolution.spec;
    bool same = old.present == desired.present;
    if (given)
    {
        /* Each spec's hyphen penalty is settled, by alignment where it is not written. */
        same = !memcmp(old.scoring, desired.scoring, sizeof(old.scoring)) &&
               old.justify == desired.justify && old.placement == desired.placement &&
               old.hyphenation == desired.hyphenation && old.protrusion == desired.protrusion &&
               old.direction == desired.direction && old.composer == desired.composer &&
               old.protrusion_amounts == desired.protrusion_amounts &&
               !memcmp(old.word_spacing, desired.word_spacing, sizeof(old.word_spacing)) &&
               !memcmp(old.glyph_scaling, desired.glyph_scaling, sizeof(old.glyph_scaling)) &&
               !memcmp(old.letter_spacing, desired.letter_spacing, sizeof(old.letter_spacing));
    }
    if (same)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The record is the document style's composition options, flat in `\\document`: its own
     * composition options are removed, last first so each takes the comma that separates it, and
     * the record's lead the list; other options and every comment stay exact. */
    r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    char bytes[2048];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (d.graph.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* The document's style is read through its graph. */
    }
    else if (!d.style || !litryn_authored_handle_is_valid(d.style->composition))
    {
        r = written
                ? document_options(s, &d, c->revision, options, bytes, sizeof(bytes), edits, &count)
                : LITRYN_OK;
    }
    else if (d.style->library)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        r = record_options_list(s, &d, written ? options : NULL, bytes, sizeof(bytes), edits);
        count = r == LITRYN_OK ? 1 : 0;
    }
    document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!count)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    return litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                          c->format_visual ? &c->target : NULL, out);
}

/* A composition field as `\\document` writes it, `hyphenate: false` or, for a part of a record,
 * `word-spacing: (desired: 90%)`; false when `value` is not one the field takes. */
static bool composition_option(litryn_composition_field field_id, long value_number,
                               char option[128])
{
    /* The record a part is written in, by its field's index; NULL for a field of its own. */
    static const char *const records[LITRYN_COMPOSITION_FIELD_COUNT] = {
        [LITRYN_COMPOSITION_WORD_SPACING_MIN] = "word-spacing",
        [LITRYN_COMPOSITION_WORD_SPACING_DESIRED] = "word-spacing",
        [LITRYN_COMPOSITION_WORD_SPACING_MAX] = "word-spacing",
        [LITRYN_COMPOSITION_GLYPH_SCALING_MIN] = "glyph-scaling",
        [LITRYN_COMPOSITION_GLYPH_SCALING_DESIRED] = "glyph-scaling",
        [LITRYN_COMPOSITION_GLYPH_SCALING_MAX] = "glyph-scaling",
        [LITRYN_COMPOSITION_LETTER_SPACING_MIN] = "letter-spacing",
        [LITRYN_COMPOSITION_LETTER_SPACING_DESIRED] = "letter-spacing",
        [LITRYN_COMPOSITION_LETTER_SPACING_MAX] = "letter-spacing",
        [LITRYN_COMPOSITION_LINE_PENALTY] = "scoring",
        [LITRYN_COMPOSITION_AUTOMATIC_PENALTY] = "scoring"};
    char value[64];
    char label[48];
    if (field_id >= LITRYN_COMPOSITION_FIELD_COUNT || field_id < 0 ||
        litryn_composition_value_text(field_id, value_number, value) != LITRYN_OK)
    {
        return false;
    }
    litryn_composition_field_label(field_id, label);
    const char *name = strchr(label, '.') ? strchr(label, '.') + 1 : label;
    const int n = records[field_id]
                      ? snprintf(option, 128, "%s: (%s: %s)", records[field_id], name, value)
                      : snprintf(option, 128, "%s: %s", name, value);
    return n > 0 && n < 128;
}

/* A style's `protrusion-amounts` written as the editor's entries (LITRYN_EDITOR_STYLE_COMPOSITION
 * of that field with text, litryn_protrusion_amounts_spell): the document's (`#document`) among
 * \document's own options, a \document declared or given its list when it has none, or a
 * declared style's in its own call. One source edit, one Undo step; a list the graph refuses
 * names its problem. */
static litryn_result amounts_style_command(litryn_editor_session *s, const litryn_editor_command *c,
                                           litryn_editor_receipt *receipt)
{
    if (c->composition_field != LITRYN_COMPOSITION_PROTRUSION_AMOUNTS || c->composition_inherit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    static const char head[] = "protrusion-amounts: ";
    litryn_spelling option, room;
    litryn_spelling_init(&option, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    litryn_vector bytes = {0};
    litryn_result r = litryn_spelling_add(&option, head);
    r = r == LITRYN_OK ? amounts_spelling(s, c, &option) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    document_settings d = {0};
    r = r == LITRYN_OK ? document_acquire(s, c->revision, &d) : r;
    const bool document = !strcmp(c->style, LITRYN_PUBLISHING_DOCUMENT_STYLE);
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && document && (!d.style || document_bare(&d)))
    {
        char *text = NULL;
        size_t capacity = 0;
        r = edit_room(&room, option.length, 64, &text, &capacity);
        r = r == LITRYN_OK
                ? document_options(s, &d, c->revision, option.bytes, text, capacity, edits, &count)
                : r;
    }
    else if (r == LITRYN_OK)
    {
        const litryn_publishing_style *style = NULL;
        for (size_t i = 0; !style && i < d.view.style_count; ++i)
        {
            style = !strcmp(d.view.styles[i].id, c->style) ? &d.view.styles[i] : NULL;
        }
        /* A library's or another file's style is not this file's to write. */
        r = !style || style->library || style->whole.source_entry ||
                    !litryn_authored_handle_is_valid(style->call)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : LITRYN_OK;
        const litryn_option_change change = {.name = "protrusion-amounts",
                                             .spelling = (const unsigned char *)option.bytes +
                                                         sizeof(head) - 1,
                                             .length = option.length - (sizeof(head) - 1)};
        r = r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), d.id,
                                                 c->revision, litryn_live_authored(s->live),
                                                 style->call, NULL, &change, 1, &bytes, edits)
                           : r;
        count = r == LITRYN_OK && (edits[0].delete_length || edits[0].insert_length);
    }
    document_release(&d);
    if (r == LITRYN_OK && count)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = proposal_edits_resolve(s, edits, count, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && count)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         edits, count, &receipt->update);
    }
    else if (r == LITRYN_OK)
    {
        receipt->update = (litryn_live_update){.revision = c->revision};
    }
    litryn_vector_destroy(&bytes);
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&option);
    return r;
}

/* An option of the document's style (LANGUAGE §6) while there is no `\\document`, or one with no
 * options: written by document_options, which writes `\\document(…)` or its option list. A reset
 * there removes nothing. *handled is false when the style's own options are planned as any
 * style's are. */
static litryn_result document_style_first(litryn_editor_session *s, const litryn_editor_command *c,
                                          bool *handled, litryn_live_update *out)
{
    *handled = false;
    document_settings d;
    litryn_result r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK || (d.style && !document_bare(&d)))
    {
        document_release(&d);
        return r;
    }
    *handled = true;
    /* The value and the option written, whole however long. */
    litryn_spelling spelling, option;
    litryn_spelling_init(&spelling, s->allocator);
    litryn_spelling_init(&option, s->allocator);
    char composed[128];
    const char *name = NULL;
    bool reset = false;
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        name = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)c->property.field);
        reset = c->property.inherit;
        r = !name   ? LITRYN_ERROR_INVALID_ARGUMENT
            : reset ? LITRYN_OK
                    : litryn_publishing_property_spelling(c->property, &spelling);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        reset = c->paragraph_inherit;
        name = litryn_publishing_paragraph_field_name(c->paragraph_field);
        if (!name)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (!reset && c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE)
        {
            /* A style's name: one the document declares (litryn_publishing_style_first_line). */
            size_t i = 0;
            while (i < d.view.style_count && strcmp(d.view.styles[i].id, c->style))
            {
                ++i;
            }
            r = i == d.view.style_count || d.view.styles[i].id[0] == '#'
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : litryn_spelling_add(&spelling, c->style);
        }
        else if (!reset)
        {
            r = d.graph.outcome == LITRYN_PUBLISHING_READY
                    ? paragraph_spelling(d.graph.result, c, &spelling)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else
    {
        reset = c->composition_inherit;
        litryn_composition_spec desired = d.resolution.spec;
        desired.present = desired.optimized = true;
        r = !reset && (d.resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       litryn_composition_set(&desired, c->composition_field,
                                              c->composition_amount) !=
                           LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                       !composition_option(c->composition_field, c->composition_amount, composed))
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_spelling_add(&option, composed);
    }
    if (r == LITRYN_OK && name && !reset)
    {
        r = litryn_spelling_add(&option, name);
        r = r == LITRYN_OK ? litryn_spelling_add(&option, ": ") : r;
        r = r == LITRYN_OK ? litryn_spelling_append(&option, spelling.bytes, spelling.length) : r;
    }
    /* Room for the edit: the option with a \\document round it, or its separators. */
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && !reset)
    {
        r = edit_room(&room, option.length, 64, &bytes, &capacity);
        r = r == LITRYN_OK
                ? document_options(s, &d, c->revision, option.bytes, bytes, capacity, edits, &count)
                : r;
    }
    document_release(&d);
    litryn_spelling_destroy(&option);
    litryn_spelling_destroy(&spelling);
    if (r == LITRYN_OK && !count)
    {
        *out = (litryn_live_update){.revision = c->revision};
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         edits, count, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

static litryn_result composition_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_live_update *out)
{
    const litryn_composition_field field_id = c->composition_field;
    const long value_number = c->composition_amount;
    if (field_id >= LITRYN_COMPOSITION_FIELD_COUNT || field_id < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    document_settings d;
    litryn_result r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_composition_resolution resolution = d.resolution;
    document_release(&d);
    if (resolution.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_live_syntax_problem_count(s->live))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Any composition option makes the record present, and a present record is optimized. */
    litryn_composition_spec desired = resolution.spec;
    desired.present = desired.optimized = true;
    const long previous = litryn_composition_value(&desired, field_id);
    char field[128];
    /* A record field (word-spacing, scoring, ...) has no value of its own: refused here. */
    if (litryn_composition_set(&desired, field_id, value_number) !=
            LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        !composition_option(field_id, value_number, field) ||
        litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((resolution.specified & (1u << field_id)) && previous == value_number)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The setting is the document style's own option, in `\\document`: planned there by the
     * style planner, or written alone when no composition is set yet, or in a new
     * `\\document(…)`. */
    r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (!resolution.spec.present)
    {
        r = document_options(s, &d, c->revision, field, bytes, sizeof(bytes), edits, &count);
    }
    else if (d.style && !d.style->library && !document_bare(&d))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_style_plan(s->allocator, litryn_live_source(s->live), d.id,
                                          litryn_live_authored(s->live), d.graph.result,
                                          c->revision, d.style->id, field_id, value_number, false,
                                          bytes, sizeof(bytes), &plan);
        if (r == LITRYN_OK)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
    }
    else
    {
        r = document_options(s, &d, c->revision, field, bytes, sizeof(bytes), edits, &count);
    }
    document_release(&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!count)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    return litryn_live_config_apply_edits(s->live, c->revision, edits, count,
                                          c->format_visual ? &c->target : NULL, out);
}

litryn_result litryn_editor_session_format_query(litryn_editor_session *s,
                                                 const litryn_editor_command *c,
                                                 litryn_editor_receipt *out)
{
    if (!s || !c || !out || c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_editor_receipt receipt = {0};
    litryn_result r = format_command(s, c, false, &receipt);
    if (r == LITRYN_OK)
    {
        *out = receipt;
    }
    return r;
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
        case LITRYN_EDITOR_PARAGRAPH_COMPOSITION:
        case LITRYN_EDITOR_DOCUMENT_IDENTITY:
        case LITRYN_EDITOR_NON_PRINTING:
        case LITRYN_EDITOR_SET_LANGUAGE:
        case LITRYN_EDITOR_SET_COMPOSITION:
        case LITRYN_EDITOR_COMPOSITION_RECORD:
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_CREATE:
        case LITRYN_EDITOR_STORY_COMPOSITION:
        case LITRYN_EDITOR_STORY_STYLE:
        case LITRYN_EDITOR_PAGE_NUMBERING:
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
        case LITRYN_EDITOR_FRAME_AUTO:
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

static bool named(const char *id, const char *bytes, size_t length)
{
    return length && strlen(id) == length && !memcmp(id, bytes, length);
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
    for (size_t i = 0; (tables & BOOK_STORIES) && i < v->source_story_count; ++i)
    {
        elsewhere |= v->stories[i].text.source_entry && named(v->stories[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_FRAMES) && i < v->source_frame_count; ++i)
    {
        elsewhere |= v->frames[i].whole.source_entry && named(v->frames[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_OWNERS) && i < v->owner_count; ++i)
    {
        elsewhere |= v->owners[i].whole.source_entry && named(v->owners[i].id, name, length);
    }
    for (size_t i = 0; (tables & BOOK_PAGES) && i < v->page_count; ++i)
    {
        elsewhere |= v->pages[i].whole.source_entry && named(v->pages[i].id, name, length);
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
 * visual target needs no lookup: another file's text has none in a book (native_presentation). */
static bool book_target_elsewhere(litryn_editor_session *s, const litryn_editor_command *c)
{
    const char *text = c->text ? c->text : "";
    const size_t text_length = c->text ? c->length : 0;
    const char *key = c->style;
    const size_t key_length = strlen(key);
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
        case LITRYN_EDITOR_FRAME_AUTO:
        case LITRYN_EDITOR_VALUE_FIX:
        case LITRYN_EDITOR_LABEL_RENAME:
        case LITRYN_EDITOR_PAGE_CREATE:
        case LITRYN_EDITOR_FRAME_FIT:
            break; /* Looked up below. */
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_CREATE:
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
        /* The first `for:` style of that command, level and kind, as
         * litryn_publishing_counter_style chooses it. */
        static const char *const commands[] = {"",      "heading",  "figure",  "list",
                                               "table", "footnote", "endnote", "equation"};
        const unsigned command = c->furniture_field;
        const char *const kind = !strcmp(c->style, "figure") ? "" : c->style;
        for (size_t i = 0; command >= 1 && command <= 7 && i < v.style_count; ++i)
        {
            const litryn_publishing_style *t = v.styles + i;
            if (!strcmp(t->for_command, commands[command]) &&
                t->for_level == (unsigned)c->frame_columns &&
                !strcmp(t->for_kind, command == 3 ? "numbered" : kind))
            {
                elsewhere = t->whole.source_entry != 0;
                break;
            }
        }
    }
    /* A new page copies its reference page's decorations as written: another file's refuse. */
    for (size_t i = 0; c->kind == LITRYN_EDITOR_PAGE_CREATE && i < v.page_count; ++i)
    {
        elsewhere |= named(v.pages[i].id, text, text_length) &&
                     v.pages[i].decorations_origin.length &&
                     v.pages[i].decorations_origin.source_entry;
    }
    /* A label by its declaration: its references in any file follow it (a book transaction). */
    if (c->kind == LITRYN_EDITOR_LABEL_RENAME && key_length)
    {
        const litryn_semantic_entry *label =
            litryn_semantic_find_label(litryn_publishing_semantics(graph.result), key);
        elsewhere = label && label->origin.source_entry;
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
    if ((c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO) &&
        c->frame_create)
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
        const litryn_publishing_frame *tail = at < v.frame_count ? v.frames + at : NULL;
        const bool extend = c->composition_value == LITRYN_FRAME_FIT_EXTEND;
        elsewhere =
            tail &&
            (tail->whole.source_entry ||
             (extend &&
              (tail->listed.source_entry ||
               (tail->story < v.story_count && v.stories[tail->story].through.source_entry) ||
               (tail->page < v.page_count && v.pages[tail->page].declaration.source_entry))));
    }
    if (c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        /* The figure by ordinal, as figure_set_command finds it. */
        const litryn_semantic_index *x = litryn_publishing_semantics(graph.result);
        const litryn_semantic_entry *entries = x->entries.data;
        size_t ordinal = 0;
        for (size_t i = 0; i < x->entries.length; ++i)
        {
            if (entries[i].kind == LITRYN_SEMANTIC_FIGURE && ordinal++ == c->frame_columns)
            {
                elsewhere = entries[i].origin.source_entry != 0;
                break;
            }
        }
    }
    litryn_publishing_report_destroy(&graph);
    return elsewhere;
}

/* Whether a command would plan from a graph holding needs-trust stand-ins (LANGUAGE §9): an
 * option Lua computes stands in as one of its kind until trust, and a planner reading the graph
 * could write that stand-in into source. Such commands wait for trust, as before stand-ins; Source,
 * page text, history and trust itself do not read the graph. */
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
    litryn_vector key = {0};
    litryn_result r = signature(s, c, &key);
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
    s->command = c->kind;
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
        litryn_authored_edit_measurement work = {0};
        /* Typing straight after a typed deletion took formatting away, the caret unmoved (the
         * same run, nothing else since), writes that formatting around the text (EDITING
         * "Inside fixed formatting"). */
        litryn_live_keep_style(
            s->live, s->typed && s->typing == s->typing_run && s->typing_deleted &&
                         litryn_source_history_get(s->history).content == s->typing_content);
        receipt.status = litryn_live_edit(s->live, c->target, c->action, c->text, c->length,
                                          &receipt.update, &work);
        size_t start = 0, length = 0, from = 0, to = 0;
        const litryn_live_edit_refusal refusal = litryn_live_edit_refused(s->live, &start, &length);
        const litryn_u64 revision = litryn_live_get(s->live).revision;
        /* Located in Source: the bytes the refused range held, between the two cells. */
        if (receipt.status != LITRYN_OK && refusal != LITRYN_LIVE_EDIT_REFUSAL_NONE &&
            litryn_source_projection_to_utf16(s->projection, revision, start, &from) == LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, start + length, &to) ==
                LITRYN_OK)
        {
            receipt.edit_refusal = (unsigned)refusal;
            receipt.has_selection = true;
            receipt.selection_from = from;
            receipt.selection_to = to;
        }
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_CREATE)
    {
        receipt.status = style_create_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_STYLE_PROPERTY ||
             c->kind == LITRYN_EDITOR_STYLE_COMPOSITION)
    {
        receipt.status = c->kind == LITRYN_EDITOR_STYLE_COMPOSITION && c->length
                             ? amounts_style_command(s, c, &receipt)
                             : style_declaration_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_STYLE)
    {
        receipt.status = story_style_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_COMPOSITION)
    {
        receipt.status = story_composition_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY)
    {
        receipt.status = frame_geometry_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_IMAGE && c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE)
    {
        receipt.status = image_group_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_IMAGE)
    {
        receipt.status =
            litryn_live_image_apply(s->live, state.epoch, c->revision, c->image_operation, c->image,
                                    c->text, c->length, &receipt.update, c->compact_source);
        if (receipt.status != LITRYN_OK && c->length)
        {
            /* The tool's file: why it was refused. */
            receipt.refusal_problem =
                litryn_live_file_problem(s->allocator, NULL, c->text, c->length);
        }
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_TREE)
    {
        receipt.status = tree_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        receipt.status = flow_set_command(s, c, &receipt.update, &receipt.refusal_problem);
    }
    else if (c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        receipt.status = figure_set_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY)
    {
        receipt.status = c->furniture_field == 9 ? exceptions_command(s, c, &receipt)
                                                 : document_identity_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        receipt.status = non_printing_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_NUMBERING)
    {
        receipt.status = page_numbering_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        receipt.status = counter_style_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC_PAINT)
    {
        receipt.status = graphic_paint_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC_LINE)
    {
        receipt.status = graphic_line_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        receipt.status = decoration_field_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_BOX_EDIT)
    {
        receipt.status = box_edit_command(s, c, &receipt.update, &receipt.refusal_problem);
    }
    else if (c->kind == LITRYN_EDITOR_LABEL_RENAME)
    {
        receipt.status = label_rename_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_VALUE_FIX ||
             c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_USE_INPUT ||
             c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        receipt.status = value_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC)
    {
        receipt.status = graphic_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FREE_MOVE)
    {
        receipt.status = free_move_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_TEXT_OBJECT_SET)
    {
        receipt.status = text_object_set_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        receipt.status = decorations_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        receipt.status = page_order_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        receipt.status = frame_thread_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO ||
             c->kind == LITRYN_EDITOR_PAGE_CREATE || c->kind == LITRYN_EDITOR_FRAME_PROPERTIES)
    {
        receipt.status = frame_record_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FRAME_FIT)
    {
        receipt.status = frame_fit_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_SET_LANGUAGE)
    {
        receipt.status = language_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_COMPOSITION_RECORD)
    {
        receipt.status = composition_record(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_COMPOSITION)
    {
        receipt.status = composition_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_FORMAT || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        receipt.status = format_command(s, c, true, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_TABLE_JOIN)
    {
        receipt.status = table_join_command(s, c, &receipt.update);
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
        if (receipt.status == LITRYN_OK)
        {
            /* The exact inverse of an accepted edit: it restores bytes that were there, so a
             * comment it brings back was already one. A book step restores its other files too,
             * each only while its bytes are still those the step left. */
            receipt.status = replay_step(s, state.epoch, c->revision, c->kind == LITRYN_EDITOR_REDO,
                                         edits, count, &receipt.update);
            if (receipt.update.committed &&
                litryn_source_projection_to_utf16(s->projection, receipt.update.revision,
                                                  restore_start,
                                                  &receipt.selection_from) == LITRYN_OK &&
                litryn_source_projection_to_utf16(s->projection, receipt.update.revision,
                                                  restore_start + restore_length,
                                                  &receipt.selection_to) == LITRYN_OK)
            {
                receipt.has_selection = true;
            }
            if (receipt.update.committed)
            {
                /* The page's caret too, at the restored text's end, as the Source pane's selection
                 * covers it: both views show the same place (EDITING "Undo and Redo"). */
                litryn_live_restored_caret(s->live, receipt.update.revision, restore_start,
                                           restore_start + restore_length);
            }
        }
    }
    if (receipt.update.committed)
    {
        receipt.patch = s->patch;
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
static bool bytes_hold_lua(const unsigned char *bytes, size_t length, bool *uses)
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
    if (bytes_hold_lua(bytes, length, &uses))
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
                   bytes_hold_lua(file, file_length, &nested);
            litryn_deallocate(s->allocator, file, file_length, 1);
        }
        if (held)
        {
            return false;
        }
    }
    return true;
}

/* The trust prompt's list (LANGUAGE "Books: included files"): each file of the bank that may hold
 * Lua, as a JSON array of paths; "" stands for the session's own file. */
static litryn_result lua_files(const litryn_editor_session *s, litryn_vector *out, size_t cap);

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
    *length = s->length;
    return s->bytes;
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

void litryn_editor_session_release_paint(litryn_editor_session *s)
{
    if (s)
    {
        litryn_live_release_paint(s->live);
    }
}

litryn_result litryn_editor_session_command_schema(litryn_editor_session *s, litryn_u64 revision,
                                                   size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_live_get(s->live).revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_result r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_command_manifest_report report = {0};
    if (r == LITRYN_OK)
    {
        const litryn_command_manifest_limits limits = {.commands = SIZE_MAX,
                                                       .schema = {.fields = 1024,
                                                                  .bytes = 1048576,
                                                                  .visits = 1048576,
                                                                  .depth = 1024,
                                                                  .storage_bytes = 4194304}};
        r = litryn_command_manifest_collect(s->allocator, litryn_live_source(s->live), entry.id,
                                            authored, limits, &report);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    /* Used libraries' declarations are data too: qualified, with no setup run. */
    litryn_vector use_list = {0};
    litryn_vector library_list = {0};
    litryn_held_text use_names;
    litryn_held_text_init(&use_names, s->allocator);
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, litryn_live_libraries(s->live), &use_list,
                                         &use_names);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&library_list, s->allocator, sizeof(litryn_command_manifest_library),
                               _Alignof(litryn_command_manifest_library));
    }
    const litryn_library_use *uses = use_list.data;
    for (size_t i = 0; r == LITRYN_OK && i < use_list.length; ++i)
    {
        if (uses[i].status == LITRYN_LIBRARY_USE_READY && uses[i].library[0])
        {
            const litryn_command_manifest_library library = {
                .qualifier = uses[i].library,
                .manifest = litryn_library_module_view(uses[i].module).manifest};
            r = litryn_vector_append(&library_list, &library, 1);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_command_manifest_json_libraries(&report, library_list.data, library_list.length,
                                                   cap, out);
    }
    litryn_vector_destroy(&library_list);
    litryn_vector_destroy(&use_list);
    litryn_held_text_destroy(&use_names);
    litryn_command_manifest_destroy(report.result);
    return r;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static litryn_result json_put(litryn_vector *v, size_t cap, const char *format, ...)
{
    char buffer[640];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof(buffer))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    return v->length + (size_t)n > cap ? LITRYN_ERROR_LIMIT
                                       : litryn_vector_append(v, buffer, (size_t)n);
}

static litryn_result json_text(litryn_vector *v, size_t cap, const char *bytes, size_t length)
{
    litryn_result r = v->length + 2 > cap ? LITRYN_ERROR_LIMIT : litryn_vector_append(v, "\"", 1);
    for (size_t i = 0; r == LITRYN_OK && i < length; ++i)
    {
        const unsigned char c = (unsigned char)bytes[i];
        r = c == '"' || c == '\\' ? json_put(v, cap, "\\%c", c)
            : c < 0x20            ? json_put(v, cap, "\\u%04x", c)
                                  : json_put(v, cap, "%c", c);
    }
    return r == LITRYN_OK ? litryn_vector_append(v, "\"", 1) : r;
}

/* A title's plain text, as the outline (and bookmarks, search) read it: its maths as the TeX it is
 * written in, the marks round it left out. */
static litryn_result json_title(litryn_vector *v, size_t cap, const char *title)
{
    litryn_result r = v->length + 2 > cap ? LITRYN_ERROR_LIMIT : litryn_vector_append(v, "\"", 1);
    for (; r == LITRYN_OK && *title; ++title)
    {
        if (*title != LITRYN_SEMANTIC_MATH_OPEN && *title != LITRYN_SEMANTIC_MATH_CLOSE)
        {
            const unsigned char c = (unsigned char)*title;
            r = c == '"' || c == '\\' ? json_put(v, cap, "\\%c", c)
                : c < 0x20            ? json_put(v, cap, "\\u%04x", c)
                                      : json_put(v, cap, "%c", c);
        }
    }
    return r == LITRYN_OK ? litryn_vector_append(v, "\"", 1) : r;
}

static litryn_result json_origin(const litryn_editor_session *s, litryn_u64 revision,
                                 litryn_vector *v, size_t cap, const char *name,
                                 litryn_authored_origin origin)
{
    size_t from = 0;
    size_t to = 0;
    /* In an included file (LANGUAGE §7): its \\include here, and which file holds it. */
    const litryn_library_include *file =
        litryn_library_book_file(litryn_live_book(s->live), origin);
    if (file)
    {
        origin = litryn_library_book_place(litryn_live_book(s->live), origin);
        litryn_result named = json_put(v, cap, ",\"%sFile\":", name);
        if (named == LITRYN_OK)
        {
            named = json_text(v, cap, file->path, strlen(file->path));
        }
        if (named != LITRYN_OK)
        {
            return named;
        }
    }
    else if (origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r =
        litryn_source_projection_to_utf16(s->projection, revision, origin.start, &from);
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_utf16(s->projection, revision, origin.start + origin.length,
                                              &to);
    }
    return r == LITRYN_OK ? json_put(v, cap, ",\"%s\":[%zu,%zu]", name, from, to) : r;
}

/* A list's own options shown in Properties (LANGUAGE §6 "Lists", §8): its kind, marker, marker
 * gap and numbering. */
static bool list_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "kind") || !strcmp(name, "marker") || !strcmp(name, "marker-gap") ||
           !strcmp(name, "numbering") || !strcmp(name, "label-style");
}

/* A numbered element's own counter options (LANGUAGE §8): `numbering:`, `start:` and the
 * `style:` it names. */
static bool counted_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "numbering") || !strcmp(name, "start") || !strcmp(name, "style") ||
           !strcmp(name, "label-style");
}

/* A `for:` style's counter options. */
static bool counter_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "numbering") || !strcmp(name, "reset-at") || !strcmp(name, "mark-style") ||
           !strcmp(name, "label-style");
}

/* A `for: \\caption` style's label option. */
static bool caption_option(const char *name, bool cell)
{
    (void)cell;
    return !strcmp(name, "label-separator");
}

/* The options `call` writes itself that `admit` names, as JSON pairs of name and value as written
 * (null when it is no UTF-8 text), appended to *out. */
static litryn_result written_options_json(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_source_id id, litryn_authored_handle call,
                                          bool (*admit)(const char *, bool), bool cell,
                                          litryn_vector *options, litryn_vector *out, size_t cap)
{
    options->length = 0;
    litryn_result r = litryn_options_read(litryn_live_source(s->live), id,
                                          litryn_live_authored(s->live), call, options);
    const litryn_option_written *own = options->data;
    bool first = true;
    for (size_t k = 0; r == LITRYN_OK && k < options->length; ++k)
    {
        if (!admit(own[k].name, cell))
        {
            continue;
        }
        r = json_put(out, cap, "%s[\"%s\",", first ? "" : ",", own[k].name);
        first = false;
        char *bytes = NULL;
        const size_t length = own[k].value.length;
        if (r == LITRYN_OK && length)
        {
            r = litryn_allocate(s->allocator, length, 1, (void **)&bytes);
        }
        if (r == LITRYN_OK && length)
        {
            r = litryn_source_copy(litryn_live_source(s->live), revision, own[k].value.start,
                                   length, bytes);
        }
        litryn_utf8_decoder decoder = {.valid = true};
        for (size_t b = 0; r == LITRYN_OK && b < length && decoder.valid; ++b)
        {
            litryn_utf8_decode_byte(&decoder, (unsigned char)bytes[b]);
        }
        if (r == LITRYN_OK)
        {
            r = decoder.valid && !decoder.need ? json_text(out, cap, bytes, length)
                                               : json_put(out, cap, "null");
        }
        if (bytes)
        {
            litryn_deallocate(s->allocator, bytes, length, 1);
        }
        /* Where its value starts, which a fixed value replaces (litryn_publishing_value_given). */
        if (r == LITRYN_OK)
        {
            r = json_put(out, cap, ",%zu]", own[k].value.start);
        }
    }
    return r;
}

static bool paragraph_field(const char *name, bool cell)
{
    return litryn_live_paragraph_field(name, cell);
}

static const char *const counted_commands[] = {"",         "heading", "figure",   "list",   "table",
                                               "footnote", "endnote", "equation", "caption"};

/* The numbered element round the paragraph at `target` (a heading, a caption's figure, a cell's
 * table, a note, an equation) in the publishing graph built for its revision: `entry` null when
 * it stands in none. The caller destroys `graph->result`. Building the graph may compose afresh,
 * so the element is found again in the result it leaves. */
static litryn_result counted_entry(litryn_editor_session *s, litryn_live_edit_target target,
                                   litryn_publishing_report *graph, litryn_publishing_view *view,
                                   litryn_source_id *id, litryn_authored_handle *counted,
                                   const litryn_semantic_entry **entry)
{
    *entry = NULL;
    litryn_result r = litryn_editor_session_publishing(s, target.revision, graph);
    if (r == LITRYN_OK && graph->result)
    {
        r = litryn_live_paragraph_counted(s->live, target, id, counted);
    }
    if (r != LITRYN_OK || !graph->result || !litryn_authored_handle_is_valid(*counted) ||
        graph->outcome != LITRYN_PUBLISHING_READY ||
        litryn_publishing_get(graph->result, view) != LITRYN_OK)
    {
        return r;
    }
    const litryn_semantic_index *x = litryn_publishing_semantics(graph->result);
    const litryn_semantic_entry *entries = x->entries.data;
    for (size_t i = 0; i < x->entries.length && !*entry; ++i)
    {
        const litryn_semantic_entry *e = entries + i;
        *entry = !e->generated && litryn_authored_handle_equal(e->node, *counted) &&
                         (e->kind == LITRYN_SEMANTIC_HEADING || e->kind == LITRYN_SEMANTIC_FIGURE ||
                          e->kind == LITRYN_SEMANTIC_TABLE || e->kind == LITRYN_SEMANTIC_NOTE ||
                          e->kind == LITRYN_SEMANTIC_EQUATION)
                     ? e
                     : NULL;
    }
    return LITRYN_OK;
}

/* A numbered element's kind as the counter style planner selects it: the command (an index of
 * `counted_commands`), the level (headings) and the figure kind, "" for the default `figure`,
 * selected as `for: \figure` alone. */
static const char *counted_kind(const litryn_semantic_entry *entry, unsigned *command,
                                unsigned *level)
{
    *command = entry->kind == LITRYN_SEMANTIC_HEADING  ? 1
               : entry->kind == LITRYN_SEMANTIC_FIGURE ? 2
               : entry->kind == LITRYN_SEMANTIC_TABLE  ? 4
               : entry->kind == LITRYN_SEMANTIC_NOTE   ? 4 + entry->level
                                                       : 7;
    *level = *command == 1 ? entry->level : 0;
    return strcmp(entry->figure_kind, "figure") ? entry->figure_kind : "";
}

/* The numbered element round a paragraph (LANGUAGE §8) as Properties shows it, `,"counted":`
 * then null or its kind (`element`, `level`, a figure's `kind`), its label (`number`), the
 * counter options it writes itself (`own`), those of the `for:` style that sets its kind's
 * options (`style`, null when none does; the planner writes there,
 * litryn_publishing_counter_style), and in a caption its `for: \\caption` style's separator
 * (`caption`). A generated element, or one the graph does not index, is null. */
static litryn_result counted_json(litryn_editor_session *s, litryn_live_edit_target target,
                                  litryn_authored_handle counted, litryn_vector *options,
                                  litryn_vector *out, size_t cap)
{
    const litryn_u64 revision = target.revision;
    const litryn_semantic_entry *entry = NULL;
    litryn_publishing_view view = {0};
    litryn_publishing_report graph = {0};
    litryn_source_id id = {0};
    /* Only a paragraph in a numbered element builds the graph; building it may compose afresh,
     * so the element is found again in the result it leaves. */
    litryn_result r = litryn_authored_handle_is_valid(counted)
                          ? counted_entry(s, target, &graph, &view, &id, &counted, &entry)
                          : LITRYN_OK;
    if (r != LITRYN_OK || !entry)
    {
        litryn_publishing_report_destroy(&graph);
        return r == LITRYN_OK ? json_put(out, cap, ",\"counted\":null") : r;
    }
    unsigned command = 0, level = 0;
    const char *selected = counted_kind(entry, &command, &level);
    r = json_put(out, cap, ",\"counted\":{\"element\":\"%s\",\"level\":%u,\"kind\":",
                 counted_commands[command], level);
    if (r == LITRYN_OK)
    {
        r = json_text(out, cap, entry->figure_kind, strlen(entry->figure_kind));
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, ",\"number\":");
    }
    if (r == LITRYN_OK)
    {
        r = json_text(out, cap, entry->number, strlen(entry->number));
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, ",\"own\":[");
    }
    if (r == LITRYN_OK)
    {
        r = written_options_json(s, revision, id, counted, counted_option, false, options, out,
                                 cap);
    }
    /* The style the planner writes: the first `for:` style of this kind (and level or kind). */
    const litryn_publishing_style *style = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !style; ++i)
    {
        const litryn_publishing_style *t = view.styles + i;
        style = !strcmp(t->for_command, counted_commands[command]) && t->for_level == level &&
                        !strcmp(t->for_kind, selected)
                    ? t
                    : NULL;
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap,
                     style && litryn_authored_handle_is_valid(style->call) ? "],\"style\":["
                                                                           : "],\"style\":null");
    }
    if (r == LITRYN_OK && style && litryn_authored_handle_is_valid(style->call))
    {
        r = written_options_json(s, revision, id, style->call, counter_option, false, options, out,
                                 cap);
        if (r == LITRYN_OK)
        {
            r = json_put(out, cap, "]");
        }
    }
    /* In a caption, its `for: \\caption` style's separator (`caption`, [] when no style writes
     * one; null outside a caption): the planner writes into the first such style. */
    litryn_authored_handle caption = litryn_authored_handle_null();
    litryn_source_id caption_id = {0};
    r = r == LITRYN_OK ? litryn_live_paragraph_caption(s->live, target, &caption_id, &caption) : r;
    const litryn_publishing_style *captions = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !captions; ++i)
    {
        const litryn_publishing_style *t = view.styles + i;
        captions = !strcmp(t->for_command, "caption") && litryn_authored_handle_is_valid(t->call)
                       ? t
                       : NULL;
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap,
                     !litryn_authored_handle_is_valid(caption) ? ",\"caption\":null}"
                                                               : ",\"caption\":[");
    }
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(caption))
    {
        r = captions ? written_options_json(s, revision, id, captions->call, caption_option, false,
                                            options, out, cap)
                     : LITRYN_OK;
        r = r == LITRYN_OK ? json_put(out, cap, "]}") : r;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

litryn_result litryn_editor_session_paragraph_fields(litryn_editor_session *s,
                                                     litryn_live_edit_target target, size_t cap,
                                                     litryn_vector *out)
{
    if (!s || !out || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector scopes = {0};
    litryn_vector options = {0};
    litryn_source_id id = {0};
    litryn_authored_handle list = litryn_authored_handle_null();
    litryn_authored_handle counted = litryn_authored_handle_null();
    litryn_result r = litryn_vector_init(&scopes, s->allocator, sizeof(litryn_live_paragraph_scope),
                                         _Alignof(litryn_live_paragraph_scope));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                               _Alignof(litryn_option_written));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_scopes(s->live, target, &id, &scopes);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_list(s->live, target, &id, &list);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_counted(s->live, target, &id, &counted);
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, "{\"scopes\":[");
    }
    const litryn_live_paragraph_scope *scope = scopes.data;
    for (size_t i = 0; r == LITRYN_OK && i < scopes.length; ++i)
    {
        r = json_put(out, cap, "%s{\"own\":%s,\"cell\":%s,\"after\":%s,\"style\":", i ? "," : "",
                     scope[i].own ? "true" : "false", scope[i].cell ? "true" : "false",
                     scope[i].after == 1   ? "true"
                     : scope[i].after == 2 ? "false"
                                           : "null");
        if (r == LITRYN_OK)
        {
            r = json_text(out, cap, scope[i].style, strlen(scope[i].style));
        }
        if (r == LITRYN_OK)
        {
            r = json_put(out, cap, ",\"fields\":[");
        }
        if (r == LITRYN_OK)
        {
            r = written_options_json(s, target.revision, id, scope[i].call, paragraph_field,
                                     scope[i].cell, &options, out, cap);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(out, cap, "]}");
        }
    }
    /* The list round the paragraph: the options it writes itself, or null. */
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap,
                     litryn_authored_handle_is_valid(list) ? "],\"list\":[" : "],\"list\":null");
    }
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(list))
    {
        r = written_options_json(s, target.revision, id, list, list_option, false, &options, out,
                                 cap);
        if (r == LITRYN_OK)
        {
            r = json_put(out, cap, "]");
        }
    }
    if (r == LITRYN_OK)
    {
        r = counted_json(s, target, counted, &options, out, cap);
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, "}");
    }
    litryn_vector_destroy(&scopes);
    litryn_vector_destroy(&options);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

litryn_result litryn_editor_session_value_given(litryn_editor_session *s, litryn_u64 revision,
                                                const unsigned char *starts, size_t length,
                                                size_t cap, litryn_vector *out)
{
    if (!s || !out || !cap || !starts || !length || length % 8)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, "{\"given\":[");
    }
    for (size_t f = 0; r == LITRYN_OK && f < length / 8; ++f)
    {
        litryn_u64 start = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            start = start << 8 | starts[f * 8 + i];
        }
        char spelling[128];
        litryn_authored_origin at = {0};
        size_t from = 0;
        size_t to = 0;
        /* Any refusal is a field with no fixed value: null, as the page shows it. */
        const bool given =
            start <= SIZE_MAX &&
            litryn_publishing_value_given(report.result, litryn_live_source(s->live),
                                          view.source_id, revision, (size_t)start, spelling,
                                          sizeof(spelling), &at) == LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start, &from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(s->projection, revision, at.start + at.length, &to) ==
                LITRYN_OK;
        r = json_put(out, cap, f ? "," : "");
        if (r == LITRYN_OK && given)
        {
            r = json_put(out, cap, "[");
            if (r == LITRYN_OK)
            {
                r = json_text(out, cap, spelling, strlen(spelling));
            }
            if (r == LITRYN_OK)
            {
                r = json_put(out, cap, ",%zu,%zu]", from, to);
            }
        }
        else if (r == LITRYN_OK)
        {
            r = json_put(out, cap, "null");
        }
    }
    if (r == LITRYN_OK)
    {
        r = json_put(out, cap, "]}");
    }
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

/* A figure's own anchor, align and span and its picture's option values, as authored; absent
 * options are absent here. */
static litryn_result outline_figure(const litryn_editor_session *s,
                                    const litryn_authored_result *authored, litryn_source_id id,
                                    const litryn_semantic_entry *e, litryn_vector *v, size_t cap)
{
    static const char *const keys[] = {"anchor", "align", "span", "file", "width", "height", "alt"};
    litryn_authored_handle visual = litryn_authored_handle_null();
    litryn_result r = litryn_semantic_figure_visual(authored, e->node, &visual);
    for (size_t k = 0; r == LITRYN_OK && litryn_authored_handle_is_valid(visual) &&
                       k < sizeof(keys) / sizeof(keys[0]);
         ++k)
    {
        litryn_authored_origin origin;
        r = litryn_semantic_option_origin(litryn_live_source(s->live), id, authored,
                                          k < 3 ? e->node : visual, keys[k], &origin);
        if (r != LITRYN_OK || !origin.length)
        {
            continue;
        }
        char bytes[1024];
        if (origin.length >= sizeof(bytes))
        {
            return LITRYN_ERROR_LIMIT;
        }
        r = litryn_authored_result_copy_origin(authored, &origin, id, litryn_live_source(s->live),
                                               bytes);
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, ",\"%s\":", keys[k]);
        }
        if (r == LITRYN_OK)
        {
            r = json_text(v, cap, bytes, origin.length);
        }
    }
    return r;
}

/* Every element a reference can name (LANGUAGE §8 "References"), in reading order: a heading, a
 * figure, a table or an equation, which take an id when they have none, and any other element
 * with an id, as `{"kind","label","number","title","generated"}` with its call's `source`. An
 * element on a non-printing layer is no target. */
static litryn_result outline_targets(const litryn_editor_session *s, litryn_u64 revision,
                                     const litryn_semantic_index *x, litryn_vector *v, size_t cap)
{
    static const char *const kinds[] = {
        [LITRYN_SEMANTIC_HEADING] = "heading", [LITRYN_SEMANTIC_FIGURE] = "figure",
        [LITRYN_SEMANTIC_ITEM] = "item",       [LITRYN_SEMANTIC_CAPTION] = NULL,
        [LITRYN_SEMANTIC_TABLE] = "table",     [LITRYN_SEMANTIC_NOTE] = "note",
        [LITRYN_SEMANTIC_ENDNOTES] = NULL,     [LITRYN_SEMANTIC_EQUATION] = "equation",
    };
    const litryn_semantic_entry *entries = x->entries.data;
    const char *comma = "";
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < x->entries.length; ++i)
    {
        const litryn_semantic_entry *e = &entries[i];
        const bool named = e->kind == LITRYN_SEMANTIC_HEADING ||
                           e->kind == LITRYN_SEMANTIC_FIGURE || e->kind == LITRYN_SEMANTIC_TABLE ||
                           e->kind == LITRYN_SEMANTIC_EQUATION;
        if ((size_t)e->kind >= sizeof(kinds) / sizeof(*kinds) || !kinds[e->kind] ||
            e->non_printing || (!named && !e->label[0]))
        {
            continue;
        }
        r = json_put(v, cap, "%s{\"kind\":\"%s\",\"label\":", comma, kinds[e->kind]);
        comma = ",";
        if (r == LITRYN_OK)
        {
            r = json_text(v, cap, e->label, strlen(e->label));
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, ",\"number\":");
        }
        if (r == LITRYN_OK)
        {
            r = json_text(v, cap, e->number, strlen(e->number));
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, ",\"title\":");
        }
        if (r == LITRYN_OK)
        {
            r = json_title(v, cap, e->title);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, ",\"generated\":%s", e->generated ? "true" : "false");
        }
        if (r == LITRYN_OK)
        {
            r = json_origin(s, revision, v, cap, "source", e->origin);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, "}");
        }
    }
    return r;
}

static bool text_object_written(const char *name, bool cell)
{
    (void)cell;
    return text_object_option(name);
}

litryn_result litryn_editor_session_text_objects(litryn_editor_session *s, litryn_u64 revision,
                                                 size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    r = r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY ? LITRYN_ERROR_INVALID_ARGUMENT
        : r == LITRYN_OK ? litryn_publishing_get(report.result, &view)
                         : r;
    litryn_vector v = {0}, options = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&v, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                            _Alignof(litryn_option_written))
                       : r;
    r = r == LITRYN_OK ? json_put(&v, cap, "{\"objects\":[") : r;
    const char *comma = "";
    for (size_t story = 0; r == LITRYN_OK && story < view.story_count; ++story)
    {
        const size_t figures = litryn_live_figure_count(s->live, story);
        for (size_t figure = 0; r == LITRYN_OK && figure < figures; ++figure)
        {
            litryn_live_text_object o;
            const litryn_result found =
                litryn_live_text_object_at(s->live, revision, story, figure, &o);
            if (found == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                continue; /* A \\figure, another file's object or a generated one. */
            }
            r = found;
            /* Its command's name: `rectangle`, `group`, `image`, an artwork's or a command's. */
            char head[48] = {0};
            const size_t read = o.length < sizeof(head) - 1 ? o.length : sizeof(head) - 1;
            r = r == LITRYN_OK
                    ? litryn_source_copy(litryn_live_source(s->live), revision, o.at, read, head)
                    : r;
            const size_t named = head[0] == '\\' ? strcspn(head + 1, "({ \t\r\n") : 0;
            const size_t page = o.frame < view.frame_count ? view.frames[o.frame].page : SIZE_MAX;
            r = r == LITRYN_OK ? json_put(&v, cap, "%s{\"story\":", comma) : r;
            r = r == LITRYN_OK
                    ? json_text(&v, cap, view.stories[story].id, strlen(view.stories[story].id))
                    : r;
            r = r == LITRYN_OK
                    ? json_put(&v, cap, ",\"figure\":%zu,\"page\":%lld,\"command\":", figure,
                               page == SIZE_MAX ? -1LL : (long long)page)
                    : r;
            r = r == LITRYN_OK ? json_text(&v, cap, head + 1, named) : r;
            r = r == LITRYN_OK ? json_put(&v, cap, ",\"free\":%s,\"inLine\":%s,\"sized\":%s",
                                          o.free ? "true" : "false", o.in_line ? "true" : "false",
                                          o.sized ? "true" : "false")
                               : r;
            r = r == LITRYN_OK
                    ? json_origin(s, revision, &v, cap, "source",
                                  (litryn_authored_origin){.start = o.at, .length = o.length})
                    : r;
            r = r == LITRYN_OK ? json_put(&v, cap, ",\"options\":[") : r;
            r = r == LITRYN_OK ? written_options_json(s, revision, view.source_id, o.command,
                                                      text_object_written, false, &options, &v, cap)
                               : r;
            r = r == LITRYN_OK ? json_put(&v, cap, "]}") : r;
            comma = ",";
        }
    }
    r = r == LITRYN_OK ? json_put(&v, cap, "]}") : r;
    litryn_vector_destroy(&options);
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_outline(litryn_editor_session *s, litryn_u64 revision,
                                            size_t cap, litryn_vector *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_vector v = {0};
    r = litryn_vector_init(&v, s->allocator, 1, 1);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        /* Refused graph: the outline is unavailable; Problems locate why. */
        r = json_put(&v, cap,
                     "{\"available\":false,\"entries\":[],\"references\":[],\"targets\":[]}");
    }
    else if (r == LITRYN_OK)
    {
        const litryn_authored_result *authored = litryn_live_authored(s->live);
        litryn_publishing_view view;
        r = litryn_publishing_get(report.result, &view);
        /* What the last composition of exactly this revision found; before that, or without
         * trust, the source alone answers and generated entries are not yet known. */
        const litryn_semantic_index *evaluated = litryn_live_semantics(s->live, revision);
        const litryn_semantic_index *x =
            evaluated ? evaluated : litryn_publishing_semantics(report.result);
        const litryn_semantic_entry *entries = x->entries.data;
        const char *comma = "";
        if (r == LITRYN_OK)
        {
            r = json_put(&v, cap, "{\"available\":true,\"entries\":[");
        }
        for (size_t i = 0; r == LITRYN_OK && i < x->entries.length; ++i)
        {
            const litryn_semantic_entry *e = &entries[i];
            if (e->kind != LITRYN_SEMANTIC_HEADING && e->kind != LITRYN_SEMANTIC_FIGURE &&
                e->kind != LITRYN_SEMANTIC_TABLE)
            {
                continue;
            }
            const bool figure = e->kind == LITRYN_SEMANTIC_FIGURE;
            r = json_put(&v, cap, "%s{\"kind\":\"%s\",\"level\":%u,\"number\":", comma,
                         figure                             ? "figure"
                         : e->kind == LITRYN_SEMANTIC_TABLE ? "table"
                                                            : "heading",
                         e->level);
            comma = ",";
            if (r == LITRYN_OK)
            {
                r = json_text(&v, cap, e->number, strlen(e->number));
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, ",\"title\":");
            }
            if (r == LITRYN_OK)
            {
                r = json_title(&v, cap, e->title);
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, ",\"label\":");
            }
            if (r == LITRYN_OK)
            {
                r = json_text(&v, cap, e->label, strlen(e->label));
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, ",\"story\":");
            }
            if (r == LITRYN_OK)
            {
                r = json_text(&v, cap, view.stories[e->story].id,
                              strlen(view.stories[e->story].id));
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, ",\"reading\":%s,\"numbered\":%s,\"generated\":%s",
                             e->reading ? "true" : "false", e->numbered ? "true" : "false",
                             e->generated ? "true" : "false");
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, &v, cap, "source", e->origin);
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, &v, cap, "reveal",
                                e->text_origin.length ? e->text_origin : e->origin);
            }
            if (r == LITRYN_OK && figure && !e->generated)
            {
                r = outline_figure(s, authored, view.source_id, e, &v, cap);
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = json_put(&v, cap, "],\"references\":[");
        }
        const litryn_semantic_reference *refs = x->references.data;
        for (size_t i = 0; r == LITRYN_OK && i < x->references.length; ++i)
        {
            const litryn_semantic_reference *q = &refs[i];
            r = json_put(&v, cap, "%s{\"kind\":\"%s\",\"label\":", i ? "," : "",
                         q->link ? "link" : "ref");
            if (r == LITRYN_OK)
            {
                r = json_text(&v, cap, q->label, strlen(q->label));
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, ",\"url\":%s", q->url ? "true" : "false");
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, &v, cap, "source", q->origin);
            }
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, &v, cap, "target", q->target);
            }
            if (r == LITRYN_OK)
            {
                r = json_put(&v, cap, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = json_put(&v, cap, "],\"targets\":[");
        }
        r = r == LITRYN_OK ? outline_targets(s, revision, x, &v, cap) : r;
        if (r == LITRYN_OK)
        {
            r = json_put(&v, cap, "]}");
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

static const char *explanation_reason(const litryn_native_explanation *e)
{
    static const char *const keeps[] = {"none", "keep-with-next", "orphans", "widows",
                                        "keep-together"};
    static const char *const transitions[] = {"none",      "next-column",    "next-frame",
                                              "next-page", "next-left-page", "next-right-page"};
    static const char *const overset[] = {"region-ran-out", "line-taller-than-region",
                                          "flow-limit"};
    switch (e->kind)
    {
        case LITRYN_NATIVE_EXPLAIN_KEEP:
            return keeps[e->reason];
        case LITRYN_NATIVE_EXPLAIN_BREAK_BEFORE:
            return transitions[e->reason];
        case LITRYN_NATIVE_EXPLAIN_OVERSET:
            return overset[e->reason];
        default:
            return "region-full";
    }
}

static litryn_result explain_events(const litryn_editor_session *s, litryn_u64 revision,
                                    const litryn_publishing_view *view, const litryn_vector *events,
                                    litryn_vector *v, size_t cap)
{
    static const char *const kinds[] = {"keep", "break-before", "region-full", "overset"};
    litryn_result r = json_put(v, cap, "\"events\":[");
    const litryn_native_explanation *list = events->data;
    for (size_t i = 0; r == LITRYN_OK && i < events->length; ++i)
    {
        const litryn_native_explanation *e = &list[i];
        const litryn_authored_origin source = {.start = e->source, .length = e->length};
        r = json_put(v, cap,
                     "%s{\"kind\":\"%s\",\"reason\":\"%s\",\"minimum\":%u,\"page\":", i ? "," : "",
                     kinds[e->kind], explanation_reason(e), e->minimum);
        if (r == LITRYN_OK)
        {
            r = e->page == SIZE_MAX ? json_put(v, cap, "null")
                                    : json_put(v, cap, "%zu", e->page + 1);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, ",\"story\":");
        }
        if (r == LITRYN_OK)
        {
            r = json_text(v, cap, view->stories[e->story].id, strlen(view->stories[e->story].id));
        }
        if (r == LITRYN_OK)
        {
            r = json_origin(s, revision, v, cap, "source", source);
        }
        if (r == LITRYN_OK && e->cause_length)
        {
            const litryn_authored_origin cause = {.start = e->cause_source,
                                                  .length = e->cause_length};
            r = json_origin(s, revision, v, cap, "cause", cause);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, "}");
        }
    }
    return r == LITRYN_OK ? json_put(v, cap, "]") : r;
}

/* Declared field names, in the paragraph record's order. */
static const char *const placement_fields[LITRYN_PUBLISHING_PARAGRAPH_FIELDS] = {
    "leading",
    "space-before",
    "space-after",
    "break-before",
    "keep-with-next",
    "orphans",
    "widows",
    "start-indent",
    "tab-size",
    "tab-stops",
    "drop-cap",
    "drop-cap-letters",
    "drop-cap-style",
    "first-indent",
    "end-indent",
    "split",
    "split-gutter",
    "span",
    "first-line-style",
    "baseline-grid-align",
    "marker",
    "marker-gap",
    "hyphenate-min-word",
    "hyphenate-before",
    "hyphenate-after",
    "hyphenate-limit",
    "hyphenate-capitalized",
    "hyphenate-zone",
    "keep-together",
    "indent-after",
    "balance-lines",
    "hyphenate-across",
};

static litryn_result explain_suppliers(const litryn_editor_session *s, litryn_u64 revision,
                                       const litryn_publishing_view *view,
                                       const litryn_live_paragraph_chain *c, litryn_vector *v,
                                       size_t cap)
{
    static const char *const scopes[LITRYN_COMPOSITION_SCOPE_COUNT] = {
        [LITRYN_COMPOSITION_ENGINE_SCOPE] = "engine",
        [LITRYN_COMPOSITION_DOCUMENT_SCOPE] = "document",
        [LITRYN_COMPOSITION_PARAGRAPH_SCOPE] = "named-style",
        [LITRYN_COMPOSITION_LOCAL_SCOPE] = "local",
        [LITRYN_COMPOSITION_ENCLOSING_SCOPE] = "enclosing"};
    litryn_result r = json_put(v, cap, ",\"paragraph\":{\"role\":");
    char role[32] = "";
    if (c->heading_level)
    {
        (void)snprintf(role, sizeof(role), "heading-%u", c->heading_level);
    }
    if (r == LITRYN_OK)
    {
        r = json_text(v, cap, role, strlen(role));
    }
    if (r == LITRYN_OK)
    {
        r = json_put(v, cap, ",\"named\":");
    }
    if (r == LITRYN_OK)
    {
        r = json_text(v, cap, c->named, strlen(c->named));
    }
    if (r == LITRYN_OK)
    {
        r = json_put(v, cap, ",\"composition\":[");
    }
    const char *comma = "";
    for (size_t f = 0; r == LITRYN_OK && f < LITRYN_COMPOSITION_FIELD_COUNT; ++f)
    {
        if (!c->chain.present[f])
        {
            continue;
        }
        char label[48];
        litryn_composition_field_label((litryn_composition_field)f, label);
        r = json_put(v, cap, "%s{\"field\":\"%s\",\"suppliers\":[", comma, label);
        comma = ",";
        const char *inner = "";
        /* Nearest first: the first supplier is the effective one. */
        for (size_t rank = 0; r == LITRYN_OK && rank < LITRYN_COMPOSITION_SCOPE_RANKS; ++rank)
        {
            const size_t scope = litryn_composition_scope_nearness(rank);
            if (!(c->chain.present[f] & (1u << scope)))
            {
                continue;
            }
            r = json_put(v, cap, "%s{\"scope\":\"%s\"", inner, scopes[scope]);
            inner = ",";
            if (r == LITRYN_OK)
            {
                r = json_origin(s, revision, v, cap, "source", c->chain.origins[f][scope]);
            }
            if (r == LITRYN_OK)
            {
                r = json_put(v, cap, "}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, "]}");
        }
    }
    if (r == LITRYN_OK)
    {
        r = json_put(v, cap, "],\"placement\":[");
    }
    /* Paragraph placement fields come from the named style and its bases, and otherwise from
     * the role or engine default. */
    comma = "";
    for (size_t f = 0; r == LITRYN_OK && f < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++f)
    {
        size_t supplier = SIZE_MAX;
        size_t named = SIZE_MAX;
        for (size_t i = 0; c->named[0] && i < view->style_count; ++i)
        {
            named = !strcmp(view->styles[i].id, c->named) ? i : named;
        }
        /* An acyclic chain of any length. */
        for (size_t at = named; at != SIZE_MAX; at = view->styles[at].base)
        {
            if (view->styles[at].paragraph.specified & (1u << f))
            {
                supplier = at;
                break;
            }
        }
        const bool role_keep = c->heading_level && f == LITRYN_PUBLISHING_KEEP_WITH_NEXT;
        if (supplier == SIZE_MAX && !role_keep)
        {
            continue;
        }
        r = json_put(v, cap, "%s{\"field\":\"%s\",\"supplier\":", comma, placement_fields[f]);
        comma = ",";
        if (r == LITRYN_OK)
        {
            r = supplier == SIZE_MAX ? json_text(v, cap, "role-default", 12)
                                     : json_text(v, cap, view->styles[supplier].id,
                                                 strlen(view->styles[supplier].id));
        }
        if (r == LITRYN_OK && supplier != SIZE_MAX)
        {
            r = json_origin(s, revision, v, cap, "source",
                            view->styles[supplier].paragraph_values[f]);
        }
        if (r == LITRYN_OK)
        {
            r = json_put(v, cap, "}");
        }
    }
    return r == LITRYN_OK ? json_put(v, cap, "]}") : r;
}

litryn_result litryn_editor_session_explain(litryn_editor_session *s, litryn_u64 revision,
                                            litryn_u64 publication,
                                            const litryn_live_edit_target *target, size_t cap,
                                            litryn_vector *out)
{
    if (!s || !out || !revision || revision != litryn_live_get(s->live).revision)
    {
        return s && out ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector events = {0};
    litryn_result r = litryn_live_explain(s->live, litryn_live_get(s->live).epoch, revision,
                                          publication, &events);
    litryn_publishing_report report = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_publishing(s, revision, &report);
    }
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    litryn_vector v = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&v, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = json_put(&v, cap, "{");
    }
    if (r == LITRYN_OK)
    {
        r = explain_events(s, revision, &view, &events, &v, cap);
    }
    if (r == LITRYN_OK && target)
    {
        /* A selection without a proved paragraph simply has no supplier chain. */
        litryn_live_paragraph_chain chain;
        if (litryn_live_paragraph_suppliers(s->live, *target, &chain) == LITRYN_OK)
        {
            r = explain_suppliers(s, revision, &view, &chain, &v, cap);
        }
    }
    if (r == LITRYN_OK)
    {
        r = json_put(&v, cap, "}");
    }
    litryn_publishing_report_destroy(&report);
    litryn_vector_destroy(&events);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
    return LITRYN_OK;
}

/* A bounded JSON listing for a host's Dependencies panel: declared data and byte identities
 * only; nothing runs and no trust is needed. */
static litryn_result json_append(litryn_vector *out, size_t cap, const char *text, int n,
                                 size_t capacity)
{
    if (n < 0 || (size_t)n >= capacity || (size_t)n > cap - out->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_vector_append(out, text, (size_t)n);
}

#define JSON_PUT(...) \
    json_append(out, cap, text, snprintf(text, sizeof(text), __VA_ARGS__), sizeof(text))

/* `length` bytes as they are, within the listing's `cap`. */
static litryn_result json_put_bytes(litryn_vector *out, size_t cap, const char *bytes,
                                    size_t length)
{
    if (length > cap - out->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* A string, whole however long, its quote, backslash and control bytes escaped: names, paths and
 * problem messages. Its other bytes are written as they are, runs at a time. */
static litryn_result json_put_string(litryn_vector *out, size_t cap, const char *string)
{
    litryn_result r = json_put_bytes(out, cap, "\"", 1);
    const char *run = string;
    for (const char *c = string; r == LITRYN_OK; ++c)
    {
        const unsigned char b = (unsigned char)*c;
        if (b && b != '"' && b != '\\' && b >= 0x20)
        {
            continue;
        }
        r = json_put_bytes(out, cap, run, (size_t)(c - run));
        if (!b)
        {
            break;
        }
        char escaped[8];
        const int n = b == '"' || b == '\\' ? snprintf(escaped, sizeof(escaped), "\\%c", b)
                                            : snprintf(escaped, sizeof(escaped), "\\u%04x", b);
        r = r == LITRYN_OK ? json_put_bytes(out, cap, escaped, (size_t)n) : r;
        run = c + 1;
    }
    return r == LITRYN_OK ? json_put_bytes(out, cap, "\"", 1) : r;
}

static litryn_result library_state_assets(litryn_editor_session *s, litryn_u64 revision, size_t cap,
                                          litryn_vector *out);

litryn_result litryn_editor_session_library_state(litryn_editor_session *s, litryn_u64 revision,
                                                  size_t cap, litryn_vector *out)
{
    char text[640];
    if (!s || !out || !cap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_result r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector use_list = {0};
    litryn_held_text use_names;
    litryn_held_text_init(&use_names, s->allocator);
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, bank, &use_list, &use_names);
    }
    const litryn_library_use *uses = use_list.data;
    const size_t count = use_list.length;
    /* The files the document includes (LANGUAGE §7): each composed one, or the one that
     * stopped composition and why. */
    const litryn_library_book *book = litryn_live_book(s->live);
    const litryn_publishing_report *refused = litryn_live_book_refusal(s->live);
    /* A refusal the graph locates in an included file: its own line and column there. */
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK && book && !refused)
    {
        r = litryn_editor_session_publishing(s, revision, &graph);
    }
    const litryn_library_include *located = graph.outcome != LITRYN_PUBLISHING_READY
                                                ? litryn_library_book_file(book, graph.origin)
                                                : NULL;
    /* A library's own session: the document refuses the library at its \\use, and the problem
     * is in this session's own bytes (EDITOR_APP "Library sessions"). */
    litryn_publishing_dependency own_problem = {0};
    if (book && book->library && graph.outcome != LITRYN_PUBLISHING_READY &&
        graph.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_LIBRARY && graph.dependency.line)
    {
        const char *main = NULL;
        const char *own = NULL;
        litryn_live_book_paths(s->live, &main, &own);
        if (own && !strcmp(own, graph.dependency.path))
        {
            own_problem = graph.dependency;
            located = NULL;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        /* A library's own session (EDITOR_APP "Library sessions"): its file is a library the
         * document at its book context uses, not one the document includes. */
        const litryn_library_book *composed = litryn_live_book(s->live);
        r = JSON_PUT("{\"trustRequired\":%s,%s\"luaFiles\":[",
                     session_authorized(s) ? "false" : "true",
                     composed && composed->library ? "\"ownLibrary\":true," : "");
        if (r == LITRYN_OK)
        {
            r = lua_files(s, out, cap);
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("],\"uses\":[");
        }
    }
    static const char *const statuses[] = {"ready", "invalid-path", "missing", "pin-differs",
                                           "refused"};
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_library_use *u = &uses[i];
        r = JSON_PUT("%s{\"library\":", i ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, u->library) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"path\":") : r;
        r = r == LITRYN_OK ? json_put_string(out, cap, u->path) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"status\":\"%s\",\"writable\":%s", statuses[u->status],
                                      u->pinned ? "false" : "true")
                           : r;
        if (r == LITRYN_OK && u->module)
        {
            const litryn_library_view library = litryn_library_module_view(u->module);
            char hex[65];
            for (size_t b = 0; b < 32; ++b)
            {
                (void)snprintf(hex + 2 * b, 3, "%02x", library.digest[b]);
            }
            r = JSON_PUT(",\"sha256\":\"%s\",\"size\":%zu,\"lua\":%s,\"commands\":%zu", hex,
                         litryn_source_length(library.source),
                         litryn_authored_handle_is_valid(library.setup) ||
                                 litryn_command_manifest_has_lua(library.manifest)
                             ? "true"
                             : "false",
                         library.manifest ? litryn_command_manifest_count(library.manifest) : 0);
            /* The library's own problem, or the document's refusal of its artwork as used. */
            size_t line = library.problem.line;
            size_t column = library.problem.column;
            const char *message = library.problem.message;
            if (library.problem.outcome == LITRYN_LIBRARY_VALID && located && located->used &&
                located->module == u->module)
            {
                litryn_library_position(located->module, graph.origin.start, &line, &column);
                message = litryn_publishing_hint_message(graph.hint);
                message =
                    message ? message : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM);
            }
            if (r == LITRYN_OK && (library.problem.outcome != LITRYN_LIBRARY_VALID ||
                                   (located && located->used && located->module == u->module)))
            {
                r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", line,
                             column);
                if (r == LITRYN_OK)
                {
                    r = json_put_string(out, cap, message);
                }
                if (r == LITRYN_OK)
                {
                    r = JSON_PUT("}");
                }
            }
            litryn_publishing_view declared = {0};
            if (r == LITRYN_OK && library.graph)
            {
                r = litryn_publishing_get(library.graph, &declared);
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT(",\"styles\":[");
            }
            for (size_t k = 0; r == LITRYN_OK && k < declared.style_count; ++k)
            {
                /* `library.style`, each name whole. */
                r = JSON_PUT("%s\"", k ? "," : "");
                r = r == LITRYN_OK ? json_put_bytes(out, cap, u->library, strlen(u->library)) : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, ".", 1) : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, declared.styles[k].id,
                                                    strlen(declared.styles[k].id))
                                   : r;
                r = r == LITRYN_OK ? json_put_bytes(out, cap, "\"", 1) : r;
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("]");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"includes\":[");
    }
    size_t listed = 0;
    for (size_t i = 0; r == LITRYN_OK && book && !refused && i < book->count; ++i)
    {
        if (book->files[i].used)
        {
            continue; /* A library's artworks, listed with its use above. */
        }
        r = JSON_PUT("%s{\"path\":", listed++ ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, book->files[i].path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"", located == book->files + i ? "refused" : "ready")
                : r;
        /* The book's main file, in an included file's session; a file another one includes. */
        const litryn_library_include *f = book->files + i;
        const litryn_library_include *parent = litryn_library_book_file(book, f->whole);
        if (r == LITRYN_OK && f->parent == LITRYN_AUTHORED_SPLICE_ROOT)
        {
            r = JSON_PUT(",\"book\":true");
        }
        else if (r == LITRYN_OK && parent)
        {
            r = JSON_PUT(",\"via\":");
            r = r == LITRYN_OK ? json_put_string(out, cap, parent->path) : r;
        }
        if (r == LITRYN_OK && located == book->files + i)
        {
            size_t line = 0;
            size_t column = 0;
            litryn_library_position(located->module, graph.origin.start, &line, &column);
            const char *message = litryn_publishing_hint_message(graph.hint);
            r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", line, column);
            if (r == LITRYN_OK)
            {
                r = json_put_string(
                    out, cap,
                    message ? message
                            : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM));
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    litryn_publishing_report_destroy(&graph);
    if (r == LITRYN_OK && refused && refused->dependency.include && refused->dependency.path &&
        refused->dependency.path[0])
    {
        const litryn_publishing_dependency *d = &refused->dependency;
        r = JSON_PUT("{\"path\":");
        r = r == LITRYN_OK ? json_put_string(out, cap, d->path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"",
                           d->kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING ? "missing"
                           : d->kind == LITRYN_PUBLISHING_DEPENDENCY_PATH  ? "invalid-path"
                                                                           : "refused")
                : r;
        if (r == LITRYN_OK && d->kind == LITRYN_PUBLISHING_DEPENDENCY_INCLUDED)
        {
            r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", d->line,
                         d->column);
            if (r == LITRYN_OK)
            {
                r = json_put_string(out, cap, d->message);
            }
            if (r == LITRYN_OK && d->chain && d->chain[0]) /* A cycle's files, in order. */
            {
                r = JSON_PUT(",\"chain\":");
                if (r == LITRYN_OK)
                {
                    r = json_put_string(out, cap, d->chain);
                }
            }
            if (r == LITRYN_OK)
            {
                r = JSON_PUT("}");
            }
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("}");
        }
    }
    if (r == LITRYN_OK && own_problem.line)
    {
        r = JSON_PUT("],\"ownProblem\":{\"line\":%zu,\"column\":%zu,\"message\":", own_problem.line,
                     own_problem.column);
        if (r == LITRYN_OK)
        {
            r = json_put_string(out, cap,
                                own_problem.message
                                    ? own_problem.message
                                    : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM));
        }
        if (r == LITRYN_OK)
        {
            r = JSON_PUT("},\"files\":[");
        }
    }
    else if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"files\":[");
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        if (r == LITRYN_OK)
        {
            r = i ? json_put_bytes(out, cap, ",", 1) : LITRYN_OK;
            r = r == LITRYN_OK ? json_put_string(out, cap, path) : r;
        }
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]");
    }
    if (r == LITRYN_OK)
    {
        r = library_state_assets(s, revision, cap, out);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("}");
    }
    litryn_vector_destroy(&use_list);
    litryn_held_text_destroy(&use_names);
    return r;
}

/* An image file's facts for the Dependencies image list, read by the engine's own readers: its
 * format, pixels as shown, natural resolution, colour, orientation, the problem it is held refused
 * with, and, when the publication is current (`uses`), how often it is placed and its lowest
 * effective resolution as placed on a printing page (LITRYN_PUBLISHING_LOW_PPI warns). */
static litryn_result image_facts(litryn_editor_session *s, litryn_u64 revision,
                                 const litryn_library_asset *asset, bool cmyk, size_t cap,
                                 litryn_vector *out)
{
    char text[640];
    const unsigned char *b = asset->bytes;
    const size_t n = asset->length;
    const bool jpeg = litryn_jpeg_signature(b, n);
    const bool pdf = litryn_pdf_signature(b, n);
    const bool svg = litryn_svg_signature(b, n);
    const bool tiff = litryn_tiff_signature(b, n);
    litryn_result r = JSON_PUT(",\"image\":{\"format\":\"%s\"", jpeg   ? "JPEG"
                                                                : pdf  ? "PDF"
                                                                : svg  ? "SVG"
                                                                : tiff ? "TIFF"
                                                                       : "PNG");
    litryn_publishing_resource file = {0};
    if (r == LITRYN_OK && !svg &&
        litryn_publishing_resource_read(s->allocator, b, n, &file) == LITRYN_OK && !pdf)
    {
        const double ppi[2] = {(double)file.ppi[0].numerator /
                                   (double)(file.ppi[0].denominator ? file.ppi[0].denominator : 1),
                               (double)file.ppi[1].numerator /
                                   (double)(file.ppi[1].denominator ? file.ppi[1].denominator : 1)};
        r = JSON_PUT(",\"pixels\":[%u,%u],\"ppi\":[%.6g,%.6g]", (unsigned)file.pixels[0],
                     (unsigned)file.pixels[1], ppi[0], ppi[1]);
    }
    litryn_image_colour colour = {0};
    litryn_image_colour_refusal why;
    if (r == LITRYN_OK && !pdf && !svg &&
        litryn_image_colour_read(s->allocator, b, n, &colour, &why) == LITRYN_OK)
    {
        /* A PNG's colour type is IHDR's tenth byte (file offset 25). */
        const unsigned type = !jpeg && !tiff && n > 25 ? b[25] : 2;
        const char *samples = jpeg || tiff             ? (colour.components == 1   ? "Grey"
                                                          : colour.components == 4 ? "CMYK"
                                                                                   : "RGB")
                              : type == 0 || type == 4 ? "Grey"
                              : type == 3              ? "RGB palette"
                                                       : "RGB";
        r = JSON_PUT(",\"colour\":\"%s, %s\",\"orientation\":%u", samples,
                     colour.space == LITRYN_IMAGE_ICC          ? "embedded ICC profile"
                     : colour.space == LITRYN_IMAGE_CALIBRATED ? "calibrated (gAMA)"
                     : colour.srgb                             ? "sRGB"
                                                               : "untagged (printed as sRGB)",
                     colour.orientation ? colour.orientation : 1);
        if (r == LITRYN_OK && colour.space == LITRYN_IMAGE_ICC)
        {
            r = JSON_PUT(",\"profileBytes\":%u", (unsigned)colour.profile_bytes);
        }
    }
    if (r == LITRYN_OK && svg && cmyk)
    {
        r = JSON_PUT(",\"blackK100\":true");
    }
    if (r == LITRYN_OK && asset->refusal != LITRYN_PUBLISHING_HINT_NONE)
    {
        r = JSON_PUT(",\"problem\":%u",
                     LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)asset->refusal);
    }
    size_t count = 0;
    uint32_t least = UINT32_MAX;
    if (r == LITRYN_OK &&
        litryn_live_image_placed(s->live, revision, asset->digest, &count, &least) == LITRYN_OK)
    {
        r = JSON_PUT(",\"uses\":%zu", count);
        if (r == LITRYN_OK && least != UINT32_MAX)
        {
            r = JSON_PUT(",\"placedPpi\":%u,\"low\":%s", (unsigned)least,
                         least < LITRYN_PUBLISHING_LOW_PPI ? "true" : "false");
        }
    }
    return r == LITRYN_OK ? JSON_PUT("}") : r;
}

/* What a font file says of itself (litryn_font_file_describe): the face a \\font added from it
 * declares, `family`, `weight` and `width` (its `font-weight:` and `font-width:`, zero where
 * unwritten) and `italic`, and its licence's `embedding`: installable, editable, preview (preview
 * and print) or restricted. A collection has its `faces` and the most restrictive of their
 * embeddings; a file that describes no face, only its embedding. */
static const char *const embedding_names[] = {"installable", "editable", "preview", "restricted"};

static litryn_result font_file_facts(const litryn_library_asset *asset, size_t cap,
                                     litryn_vector *out)
{
    char text[640];
    litryn_font_file_face face;
    const size_t faces = litryn_font_file_face_count(asset->bytes, asset->length);
    if (faces > 1)
    {
        litryn_font_embedding most = LITRYN_FONT_EMBEDDING_INSTALLABLE;
        for (size_t i = 0; i < faces; ++i)
        {
            const litryn_font_embedding e =
                litryn_font_file_embedding(asset->bytes, asset->length, i);
            most = e > most ? e : most;
        }
        return JSON_PUT(",\"font\":{\"embedding\":\"%s\",\"faces\":%zu", embedding_names[most],
                        faces);
    }
    if (!litryn_font_file_describe(asset->bytes, asset->length, 0, &face))
    {
        return JSON_PUT(
            ",\"font\":{\"embedding\":\"%s\"",
            embedding_names[litryn_font_file_embedding(asset->bytes, asset->length, 0)]);
    }
    char *family = NULL;
    litryn_result r = litryn_allocate(out->allocator, face.family_length + 1, 1, (void **)&family);
    if (r == LITRYN_OK)
    {
        litryn_font_file_family(&face, family);
        r = JSON_PUT(",\"font\":{\"embedding\":\"%s\",\"family\":",
                     embedding_names[face.embedding]);
    }
    r = r == LITRYN_OK ? json_put_string(out, cap, family) : r;
    litryn_deallocate(out->allocator, family, family ? face.family_length + 1 : 0, 1);
    return r == LITRYN_OK ? JSON_PUT(",\"weight\":%u,\"width\":%u,\"italic\":%s", face.weight,
                                     face.width, face.italic ? "true" : "false")
                          : r;
}

/* A font file's instances in use for the Dependencies list: each weight and width (thousandths) its
 * declared faces' text is drawn at in the current publication (litryn_live_face_uses), each once in
 * face-value order; a static face's are its declared ones, 400 and 100% where it declares none. */
static litryn_result font_facts(const litryn_publishing_view *view, const litryn_vector *uses,
                                const char *path, size_t cap, litryn_vector *out)
{
    char text[640];
    litryn_result r = JSON_PUT(",\"instances\":[");
    const litryn_u64 *face = uses->data;
    bool first = true;
    for (size_t i = 0; r == LITRYN_OK && i < uses->length; ++i)
    {
        const litryn_u64 id = litryn_font_face_id(face[i]);
        if (!id || id > view->font_count || strcmp(view->fonts[id - 1].path, path))
        {
            continue; /* Another file's, or the release's maths face. */
        }
        const litryn_publishing_font *declared = view->fonts + id - 1;
        const litryn_u32 code = litryn_font_face_instance(face[i]);
        const unsigned weight = code & 1023u       ? code & 1023u
                                : declared->weight ? declared->weight
                                                   : 400u;
        const unsigned width = code >> 10 ? code >> 10 : declared->width ? declared->width : 1000u;
        r = JSON_PUT("%s[%u,%u]", first ? "" : ",", weight, width);
        first = false;
    }
    return r == LITRYN_OK ? JSON_PUT("]") : r;
}

/* Whether any face of a font file has an OpenType MATH table: the faces `math-font` can name
 * (LANGUAGE §6). */
static bool math_table(const unsigned char *bytes, size_t length)
{
    bool math = false;
    for (size_t i = 0; i < litryn_font_file_face_count(bytes, length) && !math; ++i)
    {
        math = litryn_font_file_has_table(bytes, length, i, "MATH");
    }
    return math;
}

/* The families the document declares in a font file with a MATH table, each once, for Edit
 * Style's Maths font list. */
static litryn_result maths_families(const litryn_publishing_view *view,
                                    const litryn_library_asset *file, size_t cap,
                                    litryn_vector *out)
{
    char text[16];
    const char *const path = file->path;
    litryn_result r = JSON_PUT(",\"maths\":[");
    bool first = true;
    for (size_t i = 0; r == LITRYN_OK && i < view->font_count; ++i)
    {
        const litryn_publishing_font *f = view->fonts + i;
        bool seen = strcmp(f->path, path) != 0 ||
                    !litryn_font_file_has_table(file->bytes, file->length, f->index, "MATH");
        for (size_t k = 0; k < i && !seen; ++k)
        {
            seen = !strcmp(view->fonts[k].path, path) &&
                   view->fonts[k].family_length == f->family_length &&
                   !memcmp(view->fonts[k].family, f->family, f->family_length);
        }
        for (size_t b = 0; b < f->family_length && !seen; ++b)
        {
            seen = (unsigned char)f->family[b] < 0x20; /* Never a JSON control character. */
        }
        if (seen)
        {
            continue;
        }
        r = first ? LITRYN_OK : JSON_PUT(",");
        r = r == LITRYN_OK ? json_put_string(out, cap, f->family) : r;
        first = false;
    }
    return r == LITRYN_OK ? JSON_PUT("]") : r;
}

/* The release's faces the document uses, which a portable project carries (PUBLISHING
 * "Source-first project bytes"): each catalogue family it names, by name in catalogue order, and
 * whether it holds maths, so sets the release's maths face; and each release fallback family its
 * text needs, with how many characters it sets and the first of them (LANGUAGE "Selection"). */
static litryn_result release_uses(litryn_editor_session *s, const litryn_publishing_view *view,
                                  size_t cap, litryn_vector *out)
{
    char text[64];
    size_t count = 0, fallbacks = 0;
    bool maths = false;
    litryn_result r =
        litryn_live_release_uses(s->live, view, NULL, 0, &count, &maths, NULL, 0, &fallbacks);
    const char **names = NULL;
    litryn_live_fallback_use *uses = NULL;
    if (r == LITRYN_OK && count)
    {
        r = litryn_allocate(s->allocator, count * sizeof(*names), _Alignof(const char *),
                            (void **)&names);
    }
    if (r == LITRYN_OK && fallbacks)
    {
        r = litryn_allocate(s->allocator, fallbacks * sizeof(*uses),
                            _Alignof(litryn_live_fallback_use), (void **)&uses);
    }
    const size_t named = count, used = fallbacks;
    if (r == LITRYN_OK && (count || fallbacks))
    {
        r = litryn_live_release_uses(s->live, view, names, named, &count, &maths, uses, used,
                                     &fallbacks);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT(",\"release\":{\"catalogue\":[");
    }
    for (size_t f = 0; r == LITRYN_OK && f < count && f < named; ++f)
    {
        r = f ? JSON_PUT(",") : LITRYN_OK;
        r = r == LITRYN_OK ? json_put_string(out, cap, names[f]) : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"maths\":%s,\"fallback\":[", maths ? "true" : "false");
    }
    for (size_t f = 0; r == LITRYN_OK && f < fallbacks && f < used; ++f)
    {
        r = JSON_PUT("%s{\"family\":", f ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, uses[f].family) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"characters\":%zu,\"sample\":", uses[f].characters) : r;
        r = r == LITRYN_OK ? json_put_string(out, cap, uses[f].sample) : r;
        r = r == LITRYN_OK ? JSON_PUT("}") : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]}");
    }
    if (names)
    {
        litryn_deallocate(s->allocator, names, named * sizeof(*names), _Alignof(const char *));
    }
    if (uses)
    {
        litryn_deallocate(s->allocator, uses, used * sizeof(*uses),
                          _Alignof(litryn_live_fallback_use));
    }
    return r;
}

/* The files images, \\font declarations and the CMYK profile locate: what the bank holds, which the
 * current graph reads, and the one located file the graph could not resolve, since it stops at the
 * first. */
static litryn_result library_state_assets(litryn_editor_session *s, litryn_u64 revision, size_t cap,
                                          litryn_vector *out)
{
    char text[640];
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK && report.result)
    {
        r = litryn_publishing_get(report.result, &view);
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* The faces the current publication's text is drawn in, when it is current. */
    litryn_vector faces = {0};
    const bool drawn = r == LITRYN_OK && view.font_count &&
                       litryn_live_face_uses(s->live, revision, &faces) == LITRYN_OK;
    /* The release's maths face, which `math-font` names without a \\font (LANGUAGE §6). */
    if (r == LITRYN_OK && litryn_live_release_maths(s->live))
    {
        r = JSON_PUT(",\"releaseMaths\":\"%s\"", LITRYN_MATH_RELEASE_FAMILY);
    }
    if (r == LITRYN_OK && report.result)
    {
        r = release_uses(s, &view, cap, out);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT(",\"assets\":[");
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_asset_count(bank); ++i)
    {
        const litryn_library_asset asset = litryn_library_bank_asset_at(bank, i);
        /* A source that does not resolve, or whose problems leave something out, may read what
         * is not read yet: keep the closure it may need. */
        bool used = !report.result || view.problem_count;
        for (size_t k = 0; k < view.resource_count && !used; ++k)
        {
            used = !strcmp(view.resources[k].path, asset.path);
        }
        for (size_t k = 0; k < view.font_count && !used; ++k)
        {
            used = !strcmp(view.fonts[k].path, asset.path);
        }
        used = used || !strcmp(view.cmyk_profile, asset.path) ||
               litryn_live_composed_reads(s->live, revision, asset.path);
        char hex[65];
        for (size_t b = 0; b < 32; ++b)
        {
            (void)snprintf(hex + 2 * b, 3, "%02x", asset.digest[b]);
        }
        r = JSON_PUT("%s{\"path\":", i ? "," : "");
        r = r == LITRYN_OK ? json_put_string(out, cap, asset.path) : r;
        r = r == LITRYN_OK ? JSON_PUT(",\"sha256\":\"%s\",\"size\":%zu,\"used\":%s", hex,
                                      asset.length, used ? "true" : "false")
                           : r;
        if (r == LITRYN_OK &&
            litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            r = image_facts(s, revision, &asset, view.cmyk_profile[0] != 0, cap, out);
        }
        else if (r == LITRYN_OK &&
                 litryn_font_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            r = font_file_facts(&asset, cap, out);
            r = r == LITRYN_OK && drawn ? font_facts(&view, &faces, asset.path, cap, out) : r;
            r = r == LITRYN_OK ? JSON_PUT("}") : r;
        }
        if (r == LITRYN_OK && report.result &&
            litryn_font_path_valid((const unsigned char *)asset.path, strlen(asset.path)) &&
            math_table(asset.bytes, asset.length))
        {
            r = maths_families(&view, &asset, cap, out);
        }
        r = r == LITRYN_OK ? JSON_PUT("}") : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]");
    }
    /* Each file still missing or differing from its pin, its users standing in (LANGUAGE
     * "Problems and their stand-ins"): the graph's, then those only Lua in text names, found once
     * that Lua has run, by the composition; or the one that stopped the graph. */
    const litryn_publishing_dependency *composed = NULL;
    const size_t composed_count = report.outcome == LITRYN_PUBLISHING_READY
                                      ? litryn_live_composed_missing(s->live, revision, &composed)
                                      : 0;
    size_t listed = 0;
    for (size_t k = 0; r == LITRYN_OK && k < view.missing_count + composed_count + 1; ++k)
    {
        const litryn_publishing_dependency *d =
            k < view.missing_count                    ? view.missing + k
            : k < view.missing_count + composed_count ? composed + (k - view.missing_count)
            : report.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
                    (report.dependency.asset ||
                     (report.dependency.include &&
                      report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING))
                ? &report.dependency
                : NULL;
        /* A library's is its use's status; an asset is listed once. */
        bool seen = !d || !(d->asset || d->include);
        for (size_t e = 0; e < view.missing_count && k >= view.missing_count && !seen; ++e)
        {
            seen = !strcmp(view.missing[e].path, d->path);
        }
        if (seen)
        {
            continue;
        }
        r = JSON_PUT("%s{\"path\":", listed ? "," : ",\"unresolved\":[");
        r = r == LITRYN_OK ? json_put_string(out, cap, d->path) : r;
        r = r == LITRYN_OK
                ? JSON_PUT(",\"status\":\"%s\"}",
                           d->kind == LITRYN_PUBLISHING_DEPENDENCY_PIN ? "pin-differs" : "missing")
                : r;
        ++listed;
    }
    if (r == LITRYN_OK && listed)
    {
        r = JSON_PUT("]");
    }
    litryn_vector_destroy(&faces);
    litryn_publishing_report_destroy(&report);
    return r;
}

litryn_result litryn_editor_session_library_get(litryn_editor_session *s, size_t index,
                                                litryn_vector *bytes, litryn_live_resource *out)
{
    const char *path;
    const litryn_library_module *module;
    if (!s || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* After the libraries, in bank order, come the files declarations locate. */
    if (index >= litryn_library_bank_count(bank) &&
        index - litryn_library_bank_count(bank) < litryn_library_bank_asset_count(bank))
    {
        const litryn_library_asset asset =
            litryn_library_bank_asset_at(bank, index - litryn_library_bank_count(bank));
        litryn_result copied = litryn_vector_init(bytes, s->allocator, 1, 1);
        if (copied == LITRYN_OK)
        {
            copied = litryn_vector_append(bytes, asset.bytes, asset.length);
        }
        if (copied != LITRYN_OK)
        {
            litryn_vector_destroy(bytes);
            return copied;
        }
        *out = (litryn_live_resource){.bytes = bytes->data, .length = bytes->length};
        memcpy(out->digest, asset.digest, sizeof(out->digest));
        return LITRYN_OK;
    }
    litryn_result r = litryn_library_bank_at(bank, index, &path, &module);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(bytes, s->allocator, 1, 1);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_library_view library = litryn_library_module_view(module);
    const size_t length = litryn_source_length(library.source);
    r = litryn_vector_reserve(bytes, length + 1);
    if (r == LITRYN_OK && length)
    {
        r = litryn_source_copy(library.source, litryn_source_revision(library.source), 0, length,
                               bytes->data);
    }
    if (r == LITRYN_OK)
    {
        bytes->length = length;
        *out = (litryn_live_resource){.bytes = bytes->data, .length = length};
        memcpy(out->digest, library.digest, sizeof(out->digest));
    }
    return r;
}

litryn_result litryn_editor_session_facts(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_u64 publication, size_t cap, litryn_vector *out)
{
    if (!s || !session_authorized(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_live_facts(s->live, litryn_live_get(s->live).epoch, revision, publication, cap,
                             out);
}

litryn_result litryn_editor_session_preflight(litryn_editor_session *s, litryn_u64 revision,
                                              litryn_u64 publication, litryn_native_preflight *out)
{
    return s && session_authorized(s)
               ? litryn_live_preflight(s->live, litryn_live_get(s->live).epoch, revision,
                                       publication, out)
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Whether an error stands in the document's text, syntax's or lowering's: what Problems lists
 * apart from its meaning's issues, which preflight reports, and the warnings. */
static bool located_error(const litryn_editor_session *s)
{
    litryn_editor_problem problems[64];
    for (size_t at = 0, got = 64; got == 64; at += got)
    {
        got = litryn_editor_session_problems_from(s, NULL, at, problems, 64);
        for (size_t i = 0; i < got; ++i)
        {
            if (problems[i].code < LITRYN_PUBLISHING_WARNING_BASE)
            {
                return true;
            }
        }
    }
    return false;
}

static void put_word(unsigned char *at, litryn_u64 value)
{
    for (size_t i = 0; i < 8; ++i)
    {
        at[i] = (unsigned char)(value >> (56 - 8 * i));
    }
}

/* An output's refusal reason's or warning's place in this source as UTF-16 offsets, both SIZE_MAX
 * where it has none. */
static void output_place(const litryn_editor_session *s, litryn_u64 current,
                         litryn_authored_origin at, size_t *from, size_t *to)
{
    if (at.start == SIZE_MAX || at.source_entry || at.start > s->length ||
        at.length > s->length - at.start ||
        litryn_source_projection_to_utf16(s->projection, current, at.start, from) != LITRYN_OK ||
        litryn_source_projection_to_utf16(s->projection, current, at.start + at.length, to) !=
            LITRYN_OK)
    {
        *from = *to = SIZE_MAX;
    }
}

litryn_result litryn_editor_session_embedding_licensed(litryn_editor_session *s,
                                                       const unsigned char *digests, size_t count)
{
    if (!s || (count && !digests) || count > SIZE_MAX / 32)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector next = {0};
    litryn_result r = litryn_vector_init(&next, s->allocator, 1, 1);
    r = r == LITRYN_OK && count ? litryn_vector_append(&next, digests, 32 * count) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&next);
        return r;
    }
    litryn_vector_destroy(&s->licensed);
    s->licensed = next;
    return LITRYN_OK;
}

/* A proof's answer (litryn_editor_session_proof, _proof_pdfx): the file, the file after X-4's
 * warnings, or the refusal with its reasons. problems writes a document with problems as it
 * composes (litryn_live_proof_output). */
static litryn_result proof_answer(litryn_editor_session *s, litryn_u64 revision,
                                  litryn_u64 publication, bool pdf, size_t page, bool x4,
                                  int64_t time, size_t cap, bool problems, litryn_vector *out)
{
    if (!s || !session_authorized(s) || !out || (!problems && located_error(s)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_hint hints[64];
    litryn_authored_origin origins[64];
    litryn_publishing_warning warnings[64];
    uint32_t versions[64];
    litryn_live_output form = {.x4 = x4,
                               .time = time,
                               .licensed = s->licensed.data,
                               .licensed_count = s->licensed.length / 32,
                               .hints = hints,
                               .origins = origins,
                               .reasons = 64,
                               .warnings = warnings,
                               .versions = versions,
                               .warning_room = x4 ? 64 : 0};
    litryn_vector file = {0};
    litryn_result r = litryn_live_proof_output(s->live, litryn_live_get(s->live).epoch, revision,
                                               publication, pdf, page, cap, &form, problems, &file);
    const litryn_u64 current = litryn_live_get(s->live).revision;
    if (r == LITRYN_OK && !form.warning_count)
    {
        *out = file;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        /* The file after its warnings, each at its place in this source where it has one. */
        const size_t count = form.warning_count < 64 ? form.warning_count : 64,
                     head = 16 + count * 32;
        unsigned char bytes[16 + 64 * 32] = "LTXW1";
        put_word(bytes + 8, (litryn_u64)count);
        for (size_t i = 0; i < count; ++i)
        {
            size_t from = SIZE_MAX, to = SIZE_MAX;
            output_place(s, current, warnings[i].origin, &from, &to);
            unsigned char *at = bytes + 16 + i * 32;
            put_word(at, LITRYN_PUBLISHING_WARNING_BASE + (litryn_u64)warnings[i].kind);
            put_word(at + 8, from == SIZE_MAX ? UINT64_MAX : (litryn_u64)from);
            put_word(at + 16, to == SIZE_MAX ? UINT64_MAX : (litryn_u64)to);
            put_word(at + 24, versions[i]);
        }
        litryn_vector answer;
        r = litryn_vector_init(&answer, s->allocator, 1, 1);
        r = r == LITRYN_OK && file.length > SIZE_MAX - head ? LITRYN_ERROR_LIMIT : r;
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&answer, head + file.length) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&answer, bytes, head) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&answer, file.data, file.length) : r;
        litryn_vector_destroy(&file);
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&answer);
            return r;
        }
        *out = answer;
        return LITRYN_OK;
    }
    if (r != LITRYN_ERROR_INVALID_ARGUMENT || !form.count)
    {
        return r;
    }
    /* The refusal, each reason at its place in this source where it has one. */
    const size_t count = form.count < 64 ? form.count : 64;
    unsigned char bytes[8 + 64 * 24] = "LTXR1";
    for (size_t i = 0; i < count; ++i)
    {
        size_t from = SIZE_MAX, to = SIZE_MAX;
        output_place(s, current, origins[i], &from, &to);
        put_word(bytes + 8 + i * 24, LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (litryn_u64)hints[i]);
        put_word(bytes + 16 + i * 24, from == SIZE_MAX ? UINT64_MAX : (litryn_u64)from);
        put_word(bytes + 24 + i * 24, to == SIZE_MAX ? UINT64_MAX : (litryn_u64)to);
    }
    litryn_vector refusal;
    r = litryn_vector_init(&refusal, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&refusal, bytes, 8 + count * 24);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&refusal);
        return r;
    }
    *out = refusal;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_proof(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                          bool problems, litryn_vector *out)
{
    return proof_answer(s, revision, publication, pdf, page, false, 0, cap, problems, out);
}

litryn_result litryn_editor_session_proof_pdfx(litryn_editor_session *s, litryn_u64 revision,
                                               litryn_u64 publication, int64_t time, size_t cap,
                                               bool problems, litryn_vector *out)
{
    return proof_answer(s, revision, publication, true, SIZE_MAX, true, time, cap, problems, out);
}

static litryn_result lua_files(const litryn_editor_session *s, litryn_vector *out, size_t cap)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
    bool uses = false;
    size_t listed = 0;
    litryn_result r = LITRYN_OK;
    if (bytes_hold_lua(bytes, length, &uses))
    {
        r = json_put(out, cap, "\"\"");
        ++listed;
    }
    const litryn_library_bank *bank =
        uses || litryn_live_book(s->live) ? litryn_live_libraries(s->live) : NULL;
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_count(bank); ++i)
    {
        const char *path;
        const litryn_library_module *module;
        r = litryn_library_bank_at(bank, i, &path, &module);
        const litryn_library_view view =
            r == LITRYN_OK ? litryn_library_module_view(module) : (litryn_library_view){0};
        bool held = r == LITRYN_OK && (litryn_authored_handle_is_valid(view.setup) ||
                                       litryn_command_manifest_has_lua(view.manifest));
        const size_t file_length = r == LITRYN_OK ? litryn_source_length(view.source) : 0;
        unsigned char *file = NULL;
        if (!held && file_length &&
            litryn_allocate(s->allocator, file_length, 1, (void **)&file) == LITRYN_OK)
        {
            bool nested = false;
            held = litryn_source_copy(view.source, litryn_source_revision(view.source), 0,
                                      file_length, file) == LITRYN_OK &&
                   bytes_hold_lua(file, file_length, &nested);
            litryn_deallocate(s->allocator, file, file_length, 1);
        }
        if (r == LITRYN_OK && held)
        {
            r = json_put(out, cap, "%s\"%s\"", listed++ ? "," : "", path);
        }
    }
    return r;
}
