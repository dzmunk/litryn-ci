#include "editor_session.h"
#include "command_manifest.h"
#include "image_colour.h"
#include "jpeg.h"
#include "library.h"
#include "litryn/vector.h"
#include "pdf.h"
#include "presentation_value.h"
#include "preview_policy.h"
#include "svg.h"
#include "tiff.h"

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

typedef struct preparation
{
    litryn_source_history_entry *entry;
    litryn_source_projection *projection;
    unsigned char *bytes;
    size_t length;
    litryn_source_projection_patch patch;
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
        litryn_editor_problem p;
        if (litryn_live_syntax_problem(s->live, i, &diagnostic) == LITRYN_OK &&
            diagnostic.start <= s->length && diagnostic.length <= s->length - diagnostic.start &&
            litryn_source_projection_to_utf16(s->projection, revision, diagnostic.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(
                s->projection, revision, diagnostic.start + diagnostic.length, &p.to) == LITRYN_OK)
        {
            p.code = (size_t)diagnostic.code;
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    if (report && report->revision == revision && report->native_has_origin && count < capacity &&
        report->native_origin_start <= s->length &&
        report->native_origin_length <= s->length - report->native_origin_start)
    {
        litryn_editor_problem p = {.code = report->publishing_hint != LITRYN_PUBLISHING_HINT_NONE
                                               ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                     (size_t)report->publishing_hint
                                               : 1000 + (size_t)report->phase};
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
    for (size_t i = 0; report && report->revision == revision && count < capacity &&
                       i < report->semantic_issue_count;
         ++i)
    {
        const litryn_semantic_issue *issue = &report->semantic_issues[i];
        litryn_editor_problem p = {.code = 2000 + (size_t)issue->kind};
        /* In an included file: at its \\include, never at that file's offsets here. */
        const litryn_library_include *file =
            litryn_library_book_file(litryn_live_book(s->live), issue->origin);
        const litryn_authored_origin at =
            file ? litryn_library_book_place(litryn_live_book(s->live), issue->origin)
                 : issue->origin;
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
    /* Warnings last, by their own code range: they never block (LANGUAGE_12 §12). */
    for (size_t i = 0;
         report && report->revision == revision && count < capacity && i < report->warning_count;
         ++i)
    {
        const litryn_publishing_warning *w = &report->warnings[i];
        litryn_editor_problem p = {.code = LITRYN_PUBLISHING_WARNING_BASE + (size_t)w->kind};
        if (!w->origin.source_entry && w->origin.start <= s->length &&
            w->origin.length <= s->length - w->origin.start &&
            litryn_source_projection_to_utf16(s->projection, revision, w->origin.start, &p.from) ==
                LITRYN_OK &&
            litryn_source_projection_to_utf16(
                s->projection, revision, w->origin.start + w->origin.length, &p.to) == LITRYN_OK)
        {
            if (seen++ >= first)
            {
                out[count++] = p;
            }
        }
    }
    return count;
}

size_t litryn_editor_session_problems(const litryn_editor_session *s,
                                      const litryn_live_report *report, litryn_editor_problem *out,
                                      size_t capacity)
{
    return litryn_editor_session_problems_from(s, report, 0, out, capacity);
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

/* A book transaction's other files, owned by its history entry (STATUS G7g): each file's path,
 * the SHA-256 of its bytes before and after the step, and its edits with their inverse. */
typedef struct book_part
{
    char path[LITRYN_PUBLISHING_PATH_BYTES];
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
        if (strlen(f->path) >= sizeof(part->path))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        memcpy(part->path, f->path, strlen(f->path) + 1);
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
    if (r != LITRYN_OK)
    {
        book_step_release(step);
        return r;
    }
    *out = step;
    *bytes = total;
    return LITRYN_OK;
}

static litryn_result prepare(void *user, const litryn_source *source,
                             const litryn_source_edit *edits, size_t count,
                             const litryn_live_file_change *files, size_t file_count, void **out)
{
    litryn_editor_session *s = user;
    litryn_source_history_entry *entry = NULL;
    const bool replay = s->command == LITRYN_EDITOR_UNDO || s->command == LITRYN_EDITOR_REDO;
    litryn_result r = LITRYN_OK;
    if (!replay)
    {
        book_step *step = NULL;
        size_t step_bytes = 0;
        if (file_count)
        {
            r = book_step_make(s->allocator, files, file_count, &step, &step_bytes);
        }
        if (r == LITRYN_OK)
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
    *p = (preparation){.entry = entry, .length = litryn_source_length(source)};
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

litryn_result litryn_editor_session_create(litryn_allocator allocator, litryn_u64 document,
                                           const litryn_live_policy *policy, const void *bytes,
                                           size_t length, litryn_editor_session **out)
{
    return litryn_editor_session_create_with_files(allocator, document, policy, bytes, length, NULL,
                                                   0, NULL, out);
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
    litryn_source_history_destroy(s->history);
    litryn_source_projection_destroy(s->projection);
    litryn_deallocate(s->allocator, s->bytes, s->length + 1, 1);
    for (size_t i = 0; i < s->ack_count; ++i)
    {
        litryn_vector_destroy(&s->acknowledgements[i].signature);
    }
    litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_editor_session));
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
        c->kind > LITRYN_EDITOR_USE_INPUT || (c->count && !c->changes) || (c->length && !c->text) ||
        (c->kind == LITRYN_EDITOR_PAGE_TREE) != (c->tree != NULL))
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
         c->kind != LITRYN_EDITOR_FRAME_THREAD && c->kind != LITRYN_EDITOR_STORY_COMPOSER &&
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
         c->kind != LITRYN_EDITOR_USE_INPUT && c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_REPLACE_DOCUMENT && c->from > LITRYN_ERROR_REVISION_MISMATCH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_GEOMETRY || c->kind == LITRYN_EDITOR_FRAME_THREAD ||
         c->kind == LITRYN_EDITOR_STORY_COMPOSER || c->kind == LITRYN_EDITOR_STORY_STYLE ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_OWNER_DECORATIONS ||
         c->kind == LITRYN_EDITOR_PAGE_CREATE || c->kind == LITRYN_EDITOR_FRAME_PROPERTIES ||
         c->kind == LITRYN_EDITOR_FRAME_FIT || c->kind == LITRYN_EDITOR_LABEL_RENAME) &&
        (!c->length || c->length >= LITRYN_PUBLISHING_ID_BYTES || memchr(c->text, 0, c->length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
         c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_PRESET ||
         c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
         c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_PAGE_NUMBERING ||
         c->kind == LITRYN_EDITOR_GRAPHIC_PAINT || c->kind == LITRYN_EDITOR_GRAPHIC_LINE ||
         c->kind == LITRYN_EDITOR_BOX_EDIT || c->kind == LITRYN_EDITOR_DECORATION_FIELD ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_USE_INPUT) &&
        !memchr(c->style.bytes, 0, sizeof(c->style.bytes)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT && (!c->style.bytes[0] || !c->input.bytes[0] ||
                                               !memchr(c->input.bytes, 0, sizeof(c->input.bytes)) ||
                                               (c->length && memchr(c->text, 0, c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE) &&
        (!c->format_visual || !c->style.bytes[0]))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION && !c->format_visual)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY &&
        (!c->style.bytes[0] || c->property.length > 255 ||
         (c->property.length && !c->property.text)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->frame_count && (!c->frame_order || c->kind != LITRYN_EDITOR_FRAME_THREAD)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->frame_count > SIZE_MAX / (LITRYN_PUBLISHING_ID_BYTES + 8))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    for (size_t i = 0; i < c->frame_count; ++i)
    {
        if (!memchr(c->frame_order[i].bytes, 0, LITRYN_PUBLISHING_ID_BYTES))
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
        if (!memchr(c->page_order[i].bytes, 0, LITRYN_PUBLISHING_ID_BYTES))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO) !=
        (c->frame_create != NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->frame_create)
    {
        const litryn_publishing_object_id *ids[] = {&c->frame_create->id, &c->frame_create->page,
                                                    &c->frame_create->story,
                                                    &c->frame_create->after};
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            if (!memchr(ids[i]->bytes, 0, LITRYN_PUBLISHING_ID_BYTES))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        if (c->decoration_count && !c->decorations)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < c->decoration_count; ++i)
        {
            if (!c->decorations[i].bytes[0] ||
                !memchr(c->decorations[i].bytes, 0, sizeof(c->decorations[i].bytes)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if ((c->kind == LITRYN_EDITOR_GRAPHIC) != (c->graphic != NULL) ||
        (c->graphic && (c->graphic_operation > LITRYN_PUBLISHING_GRAPHIC_UPDATE ||
                        c->graphic_operation < LITRYN_PUBLISHING_GRAPHIC_CREATE ||
                        !memchr(c->graphic->id, 0, sizeof(c->graphic->id)) ||
                        !memchr(c->graphic->page_id, 0, sizeof(c->graphic->page_id)))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_IMAGE) != (c->image != NULL) ||
        (c->image && (c->image_operation > LITRYN_PUBLISHING_IMAGE_FIT ||
                      c->image_operation < LITRYN_PUBLISHING_IMAGE_CREATE ||
                      !memchr(c->image->id, 0, sizeof(c->image->id)) ||
                      !memchr(c->image->page_id, 0, sizeof(c->image->page_id)) ||
                      (c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE && c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t size =
        208 +
        (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY ? 8 + 48 * LITRYN_PUBLISHING_FRAME_LENGTHS : 0);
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
        size += 16;
    }
    if (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
        c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
        c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_PRESET ||
        c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
        c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_PAGE_NUMBERING ||
        c->kind == LITRYN_EDITOR_GRAPHIC_PAINT || c->kind == LITRYN_EDITOR_GRAPHIC_LINE ||
        c->kind == LITRYN_EDITOR_BOX_EDIT || c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        size += LITRYN_PUBLISHING_ID_BYTES;
    }
    if (c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        size += 2 * LITRYN_PUBLISHING_ID_BYTES;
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
    if (c->frame_create)
    {
        size += 4 * LITRYN_PUBLISHING_ID_BYTES + 48 * LITRYN_PUBLISHING_FRAME_LENGTHS + 16;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        size += 8 + c->frame_count * LITRYN_PUBLISHING_ID_BYTES;
    }
    if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        size += 8 + c->page_count * LITRYN_PUBLISHING_ID_BYTES;
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        size += 8 + c->decoration_count * LITRYN_PUBLISHING_ID_BYTES;
    }
    if (c->graphic)
    {
        size += 2 * LITRYN_PUBLISHING_ID_BYTES + 48 * 5 + 48;
    }
    if (c->image)
    {
        size += 2 * LITRYN_PUBLISHING_ID_BYTES + 32 + 48 * 4 + 24 * 4 + 32;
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
        /* A command of any size keeps its exact record (ROADMAP D11); only the store of past
         * receipts is budgeted, below. */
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
                                 c->compact_source};
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        r = number(&v, fields[i]);
    }
    if (c->image)
    {
        const litryn_publishing_image *image = c->image;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->id, sizeof(image->id));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->page_id, sizeof(image->page_id));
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
            r = litryn_vector_append(&v, g->id, sizeof(g->id));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, g->page_id, sizeof(g->page_id));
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
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        r = number(&v, c->decoration_count);
        for (size_t i = 0; r == LITRYN_OK && i < c->decoration_count; ++i)
        {
            r = litryn_vector_append(&v, c->decorations[i].bytes, LITRYN_PUBLISHING_ID_BYTES);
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
            r = litryn_vector_append(&v, names[i], LITRYN_PUBLISHING_ID_BYTES);
        }
        for (size_t i = 0; r == LITRYN_OK && i < tree->count; ++i)
        {
            r = litryn_vector_append(&v, tree->ids[i].bytes, LITRYN_PUBLISHING_ID_BYTES);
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
        r = number(&v, c->furniture_field);
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_columns);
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
        const litryn_publishing_object_id *ids[] = {&c->frame_create->id, &c->frame_create->page,
                                                    &c->frame_create->story,
                                                    &c->frame_create->after};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            r = litryn_vector_append(&v, ids[i]->bytes, LITRYN_PUBLISHING_ID_BYTES);
        }
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_create->columns);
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
                                    c->property.length};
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
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_count);
        }
        for (size_t i = 0; r == LITRYN_OK && i < c->frame_count; ++i)
        {
            r = litryn_vector_append(&v, c->frame_order[i].bytes, LITRYN_PUBLISHING_ID_BYTES);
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
            r = litryn_vector_append(&v, c->page_order[i].bytes, LITRYN_PUBLISHING_ID_BYTES);
        }
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
         c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_PRESET ||
         c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
         c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_PAGE_NUMBERING ||
         c->kind == LITRYN_EDITOR_GRAPHIC_PAINT || c->kind == LITRYN_EDITOR_GRAPHIC_LINE ||
         c->kind == LITRYN_EDITOR_BOX_EDIT || c->kind == LITRYN_EDITOR_DECORATION_FIELD ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH))
    {
        r = litryn_vector_append(&v, c->style.bytes, sizeof(c->style.bytes));
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        r = litryn_vector_append(&v, c->style.bytes, sizeof(c->style.bytes));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, c->input.bytes, sizeof(c->input.bytes));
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

/* One page-geometry field of a \paginate, written as a checked edit; an invalid value
 * leaves the source unchanged. */
static litryn_result flow_set_command(litryn_editor_session *s, const litryn_editor_command *c,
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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(id, c->text, c->length);
    id[c->length] = 0;
    char bytes[LITRYN_PUBLISHING_ID_BYTES + 640];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_sequence_set(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, id,
            c->furniture_field, c->furniture_length, c->frame_columns, bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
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
    char bytes[4608];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_identity(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->furniture_field, (const char *)c->text, c->length, bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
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
    char bytes[LITRYN_PUBLISHING_LAYERS * (LITRYN_PUBLISHING_ID_BYTES + 2) + 32];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_non_printing(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->composition_value, bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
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
    char bytes[256];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_page_numbering(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->furniture_field, (const char *)c->text, c->length, bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    return r;
}

/* A running head or the page count at the end of an artwork frame's text: one source edit, one
 * Undo step. */
static litryn_result decoration_field_command(litryn_editor_session *s,
                                              const litryn_editor_command *c,
                                              litryn_live_update *out)
{
    char frame[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (c->length >= sizeof(frame) || (c->length && memchr(c->text, 0, c->length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->length)
    {
        memcpy(frame, c->text, c->length);
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[96];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_decoration_field(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            frame, c->furniture_field, c->frame_columns, c->composition_value, c->paragraph_choice,
            bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    return r;
}

/* Numbering for headings of a level, figures or numbered lists, in their `for:` style: one source
 * edit, one Undo step. */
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
    char bytes[512];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_counter_style(report.result, litryn_live_source(s->live),
                                            view.source_id, c->revision, c->furniture_field,
                                            c->frame_columns, (const char *)c->text, c->length,
                                            bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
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
    char color[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (r == LITRYN_OK &&
        (!c->length || c->length >= sizeof(color) || memchr(c->text, 0, c->length)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[LITRYN_PUBLISHING_ID_BYTES];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        memcpy(color, c->text, c->length);
        r = litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                            view.source_id, c->revision, c->style.bytes, color,
                                            bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    return r;
}

/* One part of a graphic's stroke (LANGUAGE_12 §5): one transaction, one Undo step. */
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
    char value[32] = {0};
    if (r == LITRYN_OK &&
        (!c->length || c->length >= sizeof(value) || memchr(c->text, 0, c->length)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[160];
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK && c->furniture_field == 8)
    {
        /* Its overprint (LANGUAGE_12 §5): none, fill, stroke or both. */
        memcpy(value, c->text, c->length);
        r = litryn_publishing_graphic_overprint(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, c->style.bytes, value,
                                                bytes, sizeof(bytes), plan.edits);
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 10 && c->furniture_field <= 12)
    {
        /* Its text wrap (LANGUAGE_12 §5): `wrap:`, `wrap-gap:` in points, or `wrap-side:`. */
        memcpy(value, c->text, c->length);
        r = litryn_publishing_graphic_wrap(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->furniture_field - 10, value, bytes, sizeof(bytes), plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK && c->furniture_field == 9)
    {
        /* Its paint as CMYK: four shares in percent, `80 10 0 20`, written as a record. */
        memcpy(value, c->text, c->length);
        char share[4][8] = {{0}};
        char record[64];
        const int words = sscanf(value, "%7s %7s %7s %7s", share[0], share[1], share[2], share[3]);
        const int n = snprintf(record, sizeof(record), "(c: %s%%, m: %s%%, y: %s%%, k: %s%%)",
                               share[0], share[1], share[2], share[3]);
        r = words == 4 && n > 0 && (size_t)n < sizeof(record)
                ? litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, c->style.bytes,
                                                  record, bytes, sizeof(bytes), plan.edits)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK)
    {
        memcpy(value, c->text, c->length);
        r = litryn_publishing_graphic_line(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->furniture_field, value, bytes, sizeof(bytes), &plan, c->compact_source);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    return r;
}

/* One option of a box's own paint or corners (LANGUAGE_12 §5): one transaction, one Undo step. */
static litryn_result box_edit_command(litryn_editor_session *s, const litryn_editor_command *c,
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
    char value[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (r == LITRYN_OK &&
        (!c->length || c->length >= sizeof(value) || memchr(c->text, 0, c->length)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char bytes[1024]; /* A stroke written out by edge holds its line four times. */
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK && (c->furniture_field == 30 || c->furniture_field == 31))
    {
        /* A frame's vertical-align or first-baseline (STATUS "Frame alignment and growth"). */
        memcpy(value, c->text, c->length);
        r = litryn_publishing_frame_text_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->furniture_field - 30, value, bytes, sizeof(bytes), &plan, c->compact_source);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 13 && c->furniture_field <= 15)
    {
        /* A path frame's side, alignment or effect (STATUS "Text on a path"). */
        memcpy(value, c->text, c->length);
        r = litryn_publishing_frame_path_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->furniture_field - 13, value, bytes, sizeof(bytes), plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK && c->furniture_field == 12)
    {
        /* A frame's shape (LANGUAGE_12 §5): rectangle, ellipse or a declared outline's name. */
        memcpy(value, c->text, c->length);
        r = litryn_publishing_frame_shape(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, c->style.bytes, value, bytes,
                                          sizeof(bytes), plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK)
    {
        memcpy(value, c->text, c->length);
        r = litryn_publishing_box_edit(report.result, litryn_live_source(s->live), view.source_id,
                                       c->revision, c->style.bytes, c->furniture_field, value,
                                       bytes, sizeof(bytes), &plan, c->compact_source);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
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

/* Rename one label and all its references: one transaction, one Undo step. */
static litryn_result label_rename_command(litryn_editor_session *s, const litryn_editor_command *c,
                                          litryn_live_update *out)
{
    if (c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    char to[LITRYN_SEMANTIC_LABEL_BYTES];
    if (c->length >= sizeof(to))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(to, c->text, c->length);
    to[c->length] = 0;
    litryn_result r = litryn_live_frontend_prepare(s->live);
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
        r = litryn_semantic_rename_plan(litryn_live_source(s->live), entry.id, authored,
                                        c->style.bytes, to, &edits, &entries);
    }
    /* In a book the declaration is this file's (book_target_elsewhere) and its references in
     * the other files follow it in the same transaction: the edits come grouped by file. */
    const litryn_library_book *book = litryn_live_book(s->live);
    const litryn_source_edit *all = edits.data;
    const litryn_u32 *files = entries.data;
    size_t own = 0;
    while (r == LITRYN_OK && own < edits.length && !files[own])
    {
        ++own;
    }
    litryn_live_file_edit changed[LITRYN_LIBRARY_INCLUDE_FILES];
    unsigned char digests[LITRYN_LIBRARY_INCLUDE_FILES][32];
    size_t changed_count = 0;
    for (size_t at = own; r == LITRYN_OK && at < edits.length;)
    {
        const litryn_u32 file = files[at];
        size_t end = at;
        while (end < edits.length && files[end] == file)
        {
            ++end;
        }
        if (!own || !book || file > book->count || changed_count == LITRYN_LIBRARY_INCLUDE_FILES)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT; /* Another file's label is renamed there. */
            break;
        }
        memcpy(digests[changed_count],
               litryn_library_module_view(book->files[file - 1].module).digest, sizeof(digests[0]));
        changed[changed_count] = (litryn_live_file_edit){.path = book->files[file - 1].path,
                                                         .digest = digests[changed_count],
                                                         .edits = all + at,
                                                         .count = end - at};
        ++changed_count;
        at = end;
    }
    if (r == LITRYN_OK && !changed_count)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         edits.data, edits.length, out);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_live_apply_book(s->live, litryn_live_get(s->live).epoch, c->revision, all, own,
                                   changed, changed_count, false, out);
    }
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&edits);
    return r;
}

/* One checked figure field. The ordinal counts figures in logical order at this
 * exact revision. A first label refuses a name already declared or referenced. */
static litryn_result figure_set_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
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
            char name[LITRYN_SEMANTIC_LABEL_BYTES] = {0};
            if (c->length >= sizeof(name))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else
            {
                memcpy(name, c->text, c->length);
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
    char bytes[1024];
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_figure_plan(litryn_live_source(s->live), view.source_id,
                                        litryn_live_authored(s->live), figure,
                                        (litryn_semantic_figure_field)c->furniture_field, c->text,
                                        c->length, bytes, sizeof(bytes), &edit);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, edit.delete_length || edit.insert_length ? 1 : 0,
                                         out);
    }
    return r;
}

static litryn_result story_composer_command(litryn_editor_session *s,
                                            const litryn_editor_command *c, litryn_live_update *out)
{
    if (c->composition_value > 1)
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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(id, c->text, c->length);
    id[c->length] = 0;
    char bytes[LITRYN_PUBLISHING_ID_BYTES + 48];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_story_composer(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, id,
            c->composition_value != 0, bytes, sizeof(bytes), edits, &count);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(id, c->text, c->length);
    id[c->length] = 0;
    char bytes[LITRYN_PUBLISHING_ID_BYTES + 48];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_story_style(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, id, c->style.bytes, bytes,
                                          sizeof(bytes), edits, &count);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, count, out);
    }
    return r;
}

/* Whether setting one composition field over a valid merged record keeps it valid: a range keeps
 * min <= desired <= max (LANGUAGE_12 §6), so a part past another is refused before any edit. A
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

static litryn_result style_preset_command(litryn_editor_session *s, const litryn_editor_command *c,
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
    char bytes[2048];
    litryn_source_edit edit;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_create_style(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style.bytes,
            c->composition_value, bytes, sizeof(bytes), &edit, c->compact_source);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, 1, out);
    }
    return r;
}

static litryn_result style_declaration_command(litryn_editor_session *s,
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
    char bytes[640];
    litryn_publishing_style_plan plan;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_COMPOSITION && !c->composition_inherit)
    {
        /* The style as the document's style and its own chain merge it. */
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution now;
        r = litryn_composition_resolve_scope(s->allocator, litryn_live_source(s->live),
                                             view.source_id, litryn_live_authored(s->live), &budget,
                                             report.result, SIZE_MAX, c->style.bytes,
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
                                          c->style.bytes, c->composition_field,
                                          c->composition_amount, c->composition_inherit, bytes,
                                          sizeof(bytes), &plan);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        r = litryn_publishing_style_property(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, c->style.bytes,
                                             c->property, bytes, sizeof(bytes), &plan);
    }
    else if (r == LITRYN_OK)
    {
        char id[LITRYN_PUBLISHING_ID_BYTES];
        memcpy(id, c->text, c->length);
        id[c->length] = 0;
        /* A first line's style is a style's name (LANGUAGE_12 §4), the command's style. */
        r = c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE
                ? litryn_publishing_style_first_line(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision, id,
                      c->paragraph_inherit ? NULL : c->style.bytes, bytes, sizeof(bytes), &plan)
                : litryn_publishing_style_paragraph(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision, id,
                      c->paragraph_field, c->paragraph_inherit, c->paragraph_length,
                      c->paragraph_choice, bytes, sizeof(bytes), &plan);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(id, c->text, c->length);
    id[c->length] = 0;
    char bytes[64 * LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_publishing_geometry_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_frame_geometry(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, id, c->frame_fields,
                                             c->frame_lengths, bytes, sizeof(bytes), &plan);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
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
    char id[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(id, c->text, c->length);
    id[c->length] = 0;
    /* Each frame's spelling: its next frame's ID and "next:," (sized to the thread, D11). */
    const size_t capacity = c->frame_count * (LITRYN_PUBLISHING_ID_BYTES + 8) + 1;
    char *bytes = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, capacity, 1, (void **)&bytes);
    }
    litryn_publishing_thread_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_thread(report.result, litryn_live_source(s->live), view.source_id,
                                     c->revision, id, c->frame_order, c->frame_count, bytes,
                                     capacity, &plan);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_publishing_thread_plan_destroy(&plan);
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, capacity, 1);
    }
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
    char bytes[8192];
    litryn_publishing_graphic_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_edit(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->graphic_operation, c->graphic, bytes, sizeof(bytes), &plan, c->compact_source);
    }
    litryn_publishing_destroy(report.result);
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
    char owner[LITRYN_PUBLISHING_ID_BYTES];
    memcpy(owner, c->text, c->length);
    owner[c->length] = 0;
    char bytes[1280];
    const char *names[64];
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK && c->decoration_count > sizeof(names) / sizeof(*names))
    {
        r = LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->decoration_count; ++i)
    {
        names[i] = c->decorations[i].bytes;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_owner_decorations(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, owner, names,
                                                c->decoration_count, bytes, sizeof(bytes), &plan);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    return r;
}

static litryn_result page_order_command(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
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
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = litryn_live_apply(s->live, state.epoch, c->revision, plan.edits, plan.count, out);
    }
    litryn_publishing_page_plan_destroy(&plan);
    return r;
}

/* Whether the source with one edit applied would still form a graph: the one check a free-form
 * expression needs, since no planner can know what its text means. Builds and keeps nothing. */
static litryn_result proposal_resolves(litryn_editor_session *s, const litryn_source_edit *edit,
                                       bool *resolves)
{
    const litryn_source *current = litryn_live_source(s->live);
    const litryn_u64 revision = litryn_source_revision(current);
    const size_t length = litryn_source_length(current);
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
        r = litryn_vector_reserve(&proposed, length + edit->insert_length);
    }
    if (r == LITRYN_OK)
    {
        unsigned char *bytes = proposed.data;
        r = litryn_source_copy(current, revision, 0, edit->start, bytes);
        if (r == LITRYN_OK)
        {
            memcpy(bytes + edit->start, edit->insert, edit->insert_length);
            r = litryn_source_copy(current, revision, edit->start + edit->delete_length,
                                   length - edit->start - edit->delete_length,
                                   bytes + edit->start + edit->insert_length);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_create(s->allocator, proposed.data,
                                 length - edit->delete_length + edit->insert_length, &source);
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
        /* A book's proposal composes with its other files, as the session does (LANGUAGE_12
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
        litryn_publishing_destroy(composed.result);
        *resolves = r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY &&
                    graph.outcome == LITRYN_PUBLISHING_READY;
    }
    litryn_publishing_destroy(graph.result);
    litryn_library_book_destroy(&book);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_vector_destroy(&proposed);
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
    /* A shared value's expression has no length ceiling (ROADMAP D11): its edit is sized to it. */
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_USE_INPUT) &&
        c->length > sizeof(fixed) - LITRYN_PUBLISHING_ID_BYTES - 64)
    {
        if (c->length > SIZE_MAX - LITRYN_PUBLISHING_ID_BYTES - 64)
        {
            r = LITRYN_ERROR_OVERFLOW;
        }
        else
        {
            capacity = c->length + LITRYN_PUBLISHING_ID_BYTES + 64;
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
        char path[LITRYN_PUBLISHING_PATH_BYTES];
        if (c->length >= sizeof(path) || c->style.bytes[0] == 0)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            memcpy(path, c->text, c->length);
            path[c->length] = 0;
            r = litryn_publishing_font_add(
                report.result, litryn_live_source(s->live), view.source_id, c->revision,
                c->style.bytes, c->furniture_field, path, bytes, sizeof(fixed), &edits[0]);
        }
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_VALUE_SET)
    {
        r = litryn_publishing_value_set(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style.bytes, c->text, c->length, bytes,
                                        capacity, &edits[0]);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        /* One input of one use (LANGUAGE_12 §3): its value replaced, written or removed. */
        r = litryn_publishing_use_input(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style.bytes, c->input.bytes, c->text,
                                        c->length, bytes, capacity, &edits[0], c->compact_source);
        edit_count = edits[0].delete_length || edits[0].insert_length ? 1 : 0;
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
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK && c->kind != LITRYN_EDITOR_VALUE_FIX && edit_count)
    {
        bool resolves = false;
        r = proposal_resolves(s, &edits[0], &resolves);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->tree_refusal = LITRYN_PUBLISHING_TREE_VALUE_INVALID;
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
    litryn_publishing_object_id image;
    memcpy(image.bytes, c->image->id, sizeof(image.bytes));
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
    snprintf(request.name, sizeof(request.name), "%s", fits[c->image_fit]);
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
    if (r == LITRYN_OK)
    {
        litryn_publishing_tree_request request = *c->tree;
        request.compact = c->compact_source;
        r = litryn_publishing_tree_action(s->allocator, report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, &request, &plan,
                                          &receipt->tree_refusal);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = litryn_live_apply(s->live, state.epoch, c->revision, plan.edits.data, plan.edits.length,
                              &receipt->update);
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
    char bytes[4096];
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO))
    {
        r = c->kind == LITRYN_EDITOR_FRAME_AUTO
                ? litryn_publishing_create_frame_auto(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      c->frame_create, bytes, sizeof(bytes), &plan, c->compact_source)
                : litryn_publishing_create_frame(report.result, litryn_live_source(s->live),
                                                 view.source_id, c->revision, c->frame_create,
                                                 bytes, sizeof(bytes), &plan, c->compact_source);
    }
    else if (r == LITRYN_OK)
    {
        char id[LITRYN_PUBLISHING_ID_BYTES];
        memcpy(id, c->text, c->length);
        id[c->length] = 0;
        r = c->kind == LITRYN_EDITOR_FRAME_PROPERTIES
                ? litryn_publishing_frame_properties(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision, id,
                      c->frame_columns, c->frame_balance, bytes, sizeof(bytes), &plan)
                : litryn_publishing_create_page(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, id, bytes,
                                                sizeof(bytes), &plan, c->compact_source);
    }
    litryn_publishing_destroy(report.result);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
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
    litryn_publishing_destroy(report.result);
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
        char id[LITRYN_PUBLISHING_ID_BYTES];
        memcpy(id, c->text, c->length);
        id[c->length] = 0;
        r = litryn_editor_session_frame_fit(s, c->revision,
                                            (litryn_frame_fit_action)c->composition_value, id,
                                            c->compact_source, &measured);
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
    if (r == LITRYN_OK)
    {
        r = c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION
                ? litryn_live_paragraph_composition(
                      s->live, selection,
                      (litryn_live_composition_change){c->composition_field, c->composition_amount,
                                                       c->composition_inherit},
                      &receipt->format, &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE
                ? litryn_live_paragraph_style(s->live, selection, c->style.bytes, &receipt->format,
                                              &receipt->update, &post)
            : c->kind == LITRYN_EDITOR_TEXT_STYLE
                ? litryn_live_named_style(s->live, selection, c->style.bytes, &receipt->format,
                                          &receipt->update, &post)
                : litryn_live_format(s->live, selection, c->wrapper, apply, c->wrapper_state,
                                     &receipt->format, &receipt->update, &post);
        if (r == LITRYN_OK &&
            (c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION) &&
            !receipt->format.set_on)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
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

/* The document's settings live in its style (amendment 12): the style `\document(style:)` names,
 * read through the publishing graph. Configuration authority is reacquired independently of
 * visual Text authority. */
typedef struct document_settings
{
    litryn_document_config config;
    litryn_composition_resolution resolution;
    litryn_publishing_report graph; /* Owned; released by document_release. */
    litryn_publishing_view view;
    const litryn_publishing_style *style; /* NULL when the document names none. */
    litryn_source_id id;
} document_settings;

static void document_release(document_settings *d)
{
    litryn_publishing_destroy(d->graph.result);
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
        litryn_publishing_destroy(d->graph.result);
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

/* The edits that give the document's style the flat `options` (source text such as
 * `language: "da"` or `objective: fit-first, hyphenate: true`), in one transaction: inserted after
 * the subject of the style the document names, or a new `\style(basic, …)` the document then
 * names. A library's style is the library's to edit, so it refuses. */
static litryn_result document_options(litryn_editor_session *s, const document_settings *d,
                                      litryn_u64 revision, const char *options, char *bytes,
                                      size_t capacity, litryn_source_edit *edits, size_t *count)
{
    *count = 0;
    if (d->graph.outcome != LITRYN_PUBLISHING_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (d->style)
    {
        if (d->style->library || d->style->whole.source_entry) /* Or another file's. */
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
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
            litryn_live_source(s->live), revision, d->style->whole, d->style->whole, &none, &none,
            &no_comma, 1, 0, 0, false, false, NULL, name, spelling, bytes, capacity, &plan);
        if (r != LITRYN_OK)
        {
            return r;
        }
        memcpy(edits, plan.edits, plan.count * sizeof(*edits));
        *count = plan.count;
        return LITRYN_OK;
    }
    /* A new style, named `basic` unless a declaration already has that name. */
    char id[LITRYN_PUBLISHING_ID_BYTES] = "basic";
    for (unsigned n = 2; n < 100; ++n)
    {
        bool taken = false;
        for (size_t i = 0; i < d->view.style_count; ++i)
        {
            taken = taken || !strcmp(d->view.styles[i].id, id);
        }
        if (!taken)
        {
            break;
        }
        snprintf(id, sizeof(id), "basic-%u", n);
    }
    const char *eol = s->eol == LITRYN_SOURCE_EOL_CRLF ? "\r\n"
                      : s->eol == LITRYN_SOURCE_EOL_CR ? "\r"
                                                       : "\n";
    int n;
    size_t start = s->length >= 3 && !memcmp(s->bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
    size_t removed = 0;
    if (litryn_authored_handle_equal(d->config.declaration, litryn_authored_handle_null()))
    {
        n = snprintf(bytes, capacity, "\\style(%s, %s)%s\\document(style: %s)%s%s", id, options,
                     eol, id, eol, eol);
    }
    else
    {
        /* `\document(` becomes the new style, then `\document(style: id` and its own options. */
        litryn_authored_origin whole;
        const litryn_result r =
            settings_origin(litryn_live_authored(s->live), d->config.declaration,
                            LITRYN_AUTHORED_ORIGIN_WHOLE, &whole);
        if (r != LITRYN_OK)
        {
            return r;
        }
        static const char head[] = "\\document(";
        static const char bare[] = "\\document";
        if (!whole.source_entry && whole.start <= s->length &&
            s->length - whole.start >= sizeof(bare) - 1 &&
            !memcmp(s->bytes + whole.start, bare, sizeof(bare) - 1) &&
            (s->length - whole.start == sizeof(bare) - 1 ||
             s->bytes[whole.start + sizeof(bare) - 1] != '('))
        {
            /* A `\\document` without options takes the style as its first. */
            n = snprintf(bytes, capacity, "\\style(%s, %s)%s\\document(style: %s)", id, options,
                         eol, id);
            if (n < 0 || (size_t)n >= capacity)
            {
                return LITRYN_ERROR_LIMIT;
            }
            edits[0] = (litryn_source_edit){whole.start, sizeof(bare) - 1, bytes, (size_t)n};
            *count = 1;
            return LITRYN_OK;
        }
        if (whole.source_entry || whole.start > s->length ||
            s->length - whole.start < sizeof(head) - 1 ||
            memcmp(s->bytes + whole.start, head, sizeof(head) - 1))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t at = whole.start + sizeof(head) - 1;
        while (at < s->length && (s->bytes[at] == ' ' || s->bytes[at] == '\t'))
        {
            ++at;
        }
        const bool empty = at < s->length && s->bytes[at] == ')';
        start = whole.start;
        removed = sizeof(head) - 1;
        n = snprintf(bytes, capacity, "\\style(%s, %s)%s\\document(style: %s%s", id, options, eol,
                     id, empty ? "" : ", ");
    }
    if (n < 0 || (size_t)n >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    edits[0] = (litryn_source_edit){start, removed, bytes, (size_t)n};
    *count = 1;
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
        /* An included file's value is no range of this source (LANGUAGE_12 §7). */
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
    if (r == LITRYN_OK)
    {
        r = litryn_composition_resolve_scope(
            s->allocator, litryn_live_source(s->live), entry.id, litryn_live_authored(s->live),
            &budget, graph.result, SIZE_MAX, style, litryn_authored_handle_null(), &resolved);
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
    litryn_publishing_destroy(graph.result);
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
    if (node.origin_count > 64)
    {
        return LITRYN_ERROR_LIMIT;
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
    if (!c->length || c->length > 255)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char tag[256] = {0};
    memcpy(tag, c->text, c->length);
    if (!litryn_presentation_language(tag, c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    document_settings d;
    litryn_result r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_document_language language;
    r = d.config.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED ||
                litryn_live_syntax_problem_count(s->live)
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : language_acquire(s, &d, &language);
    if (r == LITRYN_OK && language.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && language.present && language.length == c->length &&
        !memcmp(language.text, tag, c->length))
    {
        document_release(&d);
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The language is set on the document's style itself, over any base or library value. */
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (r == LITRYN_OK && d.style && !d.style->library)
    {
        litryn_publishing_style_plan plan;
        const litryn_publishing_property_change change = {
            .field = LITRYN_PRESENTATION_LANGUAGE, .text = tag, .length = c->length};
        r = litryn_publishing_style_property(d.graph.result, litryn_live_source(s->live), d.id,
                                             c->revision, d.style->id, change, bytes, sizeof(bytes),
                                             &plan);
        if (r == LITRYN_OK)
        {
            memcpy(edits, plan.edits, plan.count * sizeof(*edits));
            count = plan.count;
        }
    }
    else if (r == LITRYN_OK)
    {
        char option[300];
        snprintf(option, sizeof(option), "language: \"%s\"", (const char *)tag);
        r = document_options(s, &d, c->revision, option, bytes, sizeof(bytes), edits, &count);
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

/* The document style's argument list with its composition-class options replaced by `options`
 * (NULL removes them), as one edit of the whole list. */
static litryn_result preset_list(litryn_editor_session *s, const document_settings *d,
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
    if (options)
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

static litryn_result composition_preset(litryn_editor_session *s, const litryn_editor_command *c,
                                        litryn_live_update *out)
{
    static const char *const presets[] = {
        "",
        "(objective: score-only, align: justify, hyphenate: true, "
        "glyph-scaling: (min: 99%, max: 101%), protrusion: true)",
        "(objective: score-only, align: justify, word-spacing: (min: 100%, max: 100%), "
        "glyph-scaling: (min: 99%, max: 101%), letter-spacing: (min: -0.4%, max: 0.8%))",
        "(objective: score-only, align: justify, protrusion: true)",
        "(objective: fit-first, align: justify, hyphenate: true, "
        "glyph-scaling: (min: 99%, max: 101%), protrusion: true)"};
    const unsigned which = c->composition_value;
    if (which >= sizeof(presets) / sizeof(presets[0]))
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
    litryn_composition_spec desired = litryn_composition_defaults();
    desired.present = which != 0;
    desired.justify = which != 0;
    /* Any written composition resolves as optimized; hyphenation is presets 1 and 4's. */
    desired.optimized = which != 0;
    desired.hyphenation = which == 1 || which == 4;
    desired.objective = which == 4 ? 2 : 1;
    if (which == 1 || which == 2 || which == 4)
    {
        desired.glyph_scaling[LITRYN_RANGE_MIN] = 990000;
        desired.glyph_scaling[LITRYN_RANGE_MAX] = 1010000;
    }
    desired.protrusion = which == 1 || which == 3 || which == 4;
    if (which == 2)
    {
        desired.word_spacing[LITRYN_RANGE_MIN] = desired.word_spacing[LITRYN_RANGE_MAX] = 100;
        desired.letter_spacing[LITRYN_RANGE_MIN] = -40;
        desired.letter_spacing[LITRYN_RANGE_MAX] = 80;
    }
    if (which && litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_composition_spec old = resolution.spec;
    bool same = old.present == desired.present;
    if (which)
    {
        same = same && !memcmp(old.scoring, desired.scoring, sizeof(old.scoring)) &&
               old.objective == desired.objective && old.optimized == desired.optimized &&
               old.justify == desired.justify && old.placement == desired.placement &&
               old.hyphenation == desired.hyphenation && old.protrusion == desired.protrusion &&
               !memcmp(old.word_spacing, desired.word_spacing, sizeof(old.word_spacing)) &&
               !memcmp(old.glyph_scaling, desired.glyph_scaling, sizeof(old.glyph_scaling)) &&
               !memcmp(old.letter_spacing, desired.letter_spacing, sizeof(old.letter_spacing));
    }
    if (same)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* A preset is the document style's composition options (amendment 12): its own composition
     * options are removed, last first so each takes the comma that separates it, and the
     * preset's are written after the subject; other options and every comment stay exact. */
    char options[400] = {0};
    if (which)
    {
        const size_t length = strlen(presets[which]);
        memcpy(options, presets[which] + 1, length - 2); /* Without the record's parentheses. */
    }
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
        r = which
                ? document_options(s, &d, c->revision, options, bytes, sizeof(bytes), edits, &count)
                : LITRYN_OK;
    }
    else if (d.style->library)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        r = preset_list(s, &d, which ? options : NULL, bytes, sizeof(bytes), edits);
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

static litryn_result composition_command(litryn_editor_session *s, const litryn_editor_command *c,
                                         litryn_live_update *out)
{
    const litryn_composition_field field_id = c->composition_field;
    const long value_number = c->composition_amount;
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
    litryn_composition_spec desired = resolution.spec;
    desired.present = true;
    const long previous = litryn_composition_value(&desired, field_id);
    char value[64];
    /* A record field (word-spacing, scoring, ...) has no value of its own: refused here. */
    if (litryn_composition_set(&desired, field_id, value_number) !=
            LITRYN_DOCUMENT_CONFIG_RESOLVED ||
        litryn_composition_value_text(field_id, value_number, value) != LITRYN_OK ||
        litryn_composition_validate(&desired) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((resolution.specified & (1u << field_id)) && previous == value_number)
    {
        *out = (litryn_live_update){.revision = c->revision};
        return LITRYN_OK;
    }
    /* The setting is the document style's own option (amendment 12): planned there by the style
     * planner, or written with `objective: fit-first` when no composition is set yet, or as a new
     * style the document names. */
    char label[48];
    litryn_composition_field_label(field_id, label);
    const char *name = strchr(label, '.') ? strchr(label, '.') + 1 : label;
    char field[128];
    if (records[field_id])
    {
        snprintf(field, sizeof(field), "%s: (%s: %s)", records[field_id], name, value);
    }
    else
    {
        snprintf(field, sizeof(field), "%s: %s", name, value);
    }
    r = document_acquire(s, c->revision, &d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    char bytes[640];
    litryn_source_edit edits[2];
    size_t count = 0;
    if (!resolution.spec.present && field_id != LITRYN_COMPOSITION_OBJECTIVE)
    {
        char options[192];
        snprintf(options, sizeof(options), "objective: fit-first, %s", field);
        r = document_options(s, &d, c->revision, options, bytes, sizeof(bytes), edits, &count);
    }
    else if (d.style && !d.style->library)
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

/* Commands a book admits (LANGUAGE_12 §7): each kind's planners were audited to plan only the
 * session's own file's bytes, each refusing a target of another file itself, and each is shown
 * so by a test of both outcomes (test_includes.c). Others refuse in a book until then, as do
 * edits needing several files (no book-level transaction). */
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
        case LITRYN_EDITOR_COMPOSITION_PRESET:
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_PRESET:
        case LITRYN_EDITOR_STORY_COMPOSER:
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
            return true;
        default:
            return false;
    }
}

/* A fixed id buffer's length, or 0 when it holds no terminator (it names nothing then). */
static size_t id_length(const char *id, size_t size)
{
    const char *end = memchr(id, 0, size);
    return end ? (size_t)(end - id) : 0;
}

static bool named(const char *id, const char *bytes, size_t length)
{
    return length && length < LITRYN_PUBLISHING_ID_BYTES && strlen(id) == length &&
           !memcmp(id, bytes, length);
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
    const char *key = c->style.bytes;
    const char *end = memchr(key, 0, sizeof(c->style.bytes));
    const size_t key_length = end ? (size_t)(end - key) : 0;
    unsigned by_key = 0;
    unsigned by_text = 0;
    bool document = false;
    switch (c->kind)
    {
        case LITRYN_EDITOR_DOCUMENT_IDENTITY:
        case LITRYN_EDITOR_NON_PRINTING:
        case LITRYN_EDITOR_SET_LANGUAGE:
        case LITRYN_EDITOR_SET_COMPOSITION:
        case LITRYN_EDITOR_COMPOSITION_PRESET:
            document = true;
            break;
        case LITRYN_EDITOR_COUNTER_STYLE:
        case LITRYN_EDITOR_FIGURE_SET:
        case LITRYN_EDITOR_GRAPHIC:
        case LITRYN_EDITOR_FRAME_CREATE:
        case LITRYN_EDITOR_FRAME_AUTO:
        case LITRYN_EDITOR_VALUE_FIX:
        case LITRYN_EDITOR_LABEL_RENAME:
        case LITRYN_EDITOR_PAGE_CREATE:
            break; /* Looked up below. */
        case LITRYN_EDITOR_STYLE_PROPERTY:
        case LITRYN_EDITOR_STYLE_COMPOSITION:
        case LITRYN_EDITOR_STYLE_PRESET:
            by_key = BOOK_STYLES;
            break;
        case LITRYN_EDITOR_STYLE_PARAGRAPH:
            by_text = BOOK_STYLES;
            break;
        case LITRYN_EDITOR_STORY_COMPOSER:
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
        litryn_publishing_destroy(graph.result);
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
        /* The first `for:` style of that command and level, as litryn_publishing_counter_style
         * chooses it. */
        static const char *const commands[] = {"", "heading", "figure", "list"};
        const unsigned command = c->furniture_field;
        for (size_t i = 0; command >= 1 && command <= 3 && i < v.style_count; ++i)
        {
            const litryn_publishing_style *t = v.styles + i;
            if (!strcmp(t->for_command, commands[command]) &&
                t->for_level == (unsigned)c->frame_columns &&
                (command != 3 || !strcmp(t->for_kind, "numbered")))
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
    /* A graphic by #N, and the page it is placed on. */
    if (c->kind == LITRYN_EDITOR_GRAPHIC && c->graphic)
    {
        const litryn_publishing_graphic *g = c->graphic;
        elsewhere |=
            named_elsewhere(&v, BOOK_NODES, g->id, id_length(g->id, sizeof(g->id))) ||
            named_elsewhere(&v, BOOK_PAGES, g->page_id, id_length(g->page_id, sizeof(g->page_id)));
    }
    /* A new frame's page, the story it threads into and the frame it follows. */
    if ((c->kind == LITRYN_EDITOR_FRAME_CREATE || c->kind == LITRYN_EDITOR_FRAME_AUTO) &&
        c->frame_create)
    {
        const litryn_publishing_frame_create *f = c->frame_create;
        elsewhere |= named_elsewhere(&v, BOOK_PAGES, f->page.bytes,
                                     id_length(f->page.bytes, sizeof(f->page.bytes))) ||
                     named_elsewhere(&v, BOOK_STORIES, f->story.bytes,
                                     id_length(f->story.bytes, sizeof(f->story.bytes))) ||
                     named_elsewhere(&v, BOOK_FRAMES, f->after.bytes,
                                     id_length(f->after.bytes, sizeof(f->after.bytes)));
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
    litryn_publishing_destroy(graph.result);
    return elsewhere;
}

/* Whether a command would plan from a graph holding needs-trust stand-ins (LANGUAGE_12 §9a): an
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
    litryn_publishing_destroy(graph.result);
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
    if (c->revision != state.revision)
    {
        receipt.status = LITRYN_ERROR_REVISION_MISMATCH;
    }
    else if (litryn_live_book(s->live) && (!book_admits(c->kind) || book_target_elsewhere(s, c)))
    {
        /* A book's planners read one graph of several files; only the kinds shown to plan the
         * session's own file's bytes run, and only on its own targets (LANGUAGE_12 §7). */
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
    else if (c->kind == LITRYN_EDITOR_STYLE_PRESET)
    {
        receipt.status = style_preset_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_STYLE_PROPERTY ||
             c->kind == LITRYN_EDITOR_STYLE_COMPOSITION)
    {
        receipt.status = style_declaration_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_STYLE)
    {
        receipt.status = story_style_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_STORY_COMPOSER)
    {
        receipt.status = story_composer_command(s, c, &receipt.update);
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
            receipt.image_refusal =
                litryn_live_image_problem(s->allocator, NULL, c->text, c->length);
        }
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_TREE)
    {
        receipt.status = tree_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        receipt.status = flow_set_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        receipt.status = figure_set_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY)
    {
        receipt.status = document_identity_command(s, c, &receipt.update);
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
        receipt.status = box_edit_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_LABEL_RENAME)
    {
        receipt.status = label_rename_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_VALUE_FIX ||
             c->kind == LITRYN_EDITOR_FONT_ADD || c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        receipt.status = value_command(s, c, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_GRAPHIC)
    {
        receipt.status = graphic_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        receipt.status = decorations_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        receipt.status = page_order_command(s, c, &receipt.update);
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
    else if (c->kind == LITRYN_EDITOR_COMPOSITION_PRESET)
    {
        receipt.status = composition_preset(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_COMPOSITION)
    {
        receipt.status = composition_command(s, c, &receipt.update);
    }
    else if (c->kind == LITRYN_EDITOR_SET_FORMAT || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE ||
             c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION)
    {
        receipt.status = format_command(s, c, true, &receipt);
    }
    else if (c->kind == LITRYN_EDITOR_EXPORT_SNAPSHOT)
    {
        receipt.status = export_snapshot(s, &receipt.snapshot);
    }
    else if (c->kind == LITRYN_EDITOR_MARK_SNAPSHOT)
    {
        receipt.status = mark_snapshot(s, c->snapshot, c->saved);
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
             * each only while its bytes are still those the step left (STATUS G7g). */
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
        }
    }
    if (receipt.update.committed)
    {
        receipt.patch = s->patch;
    }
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
    for (size_t i = 0; i + 4 <= length; ++i)
    {
        /* A file an \\include names may \\use a library too (LANGUAGE_12 §7). */
        *uses |= bytes[i] == '\\' && (!memcmp(bytes + i + 1, "use", 3) ||
                                      (i + 8 <= length && !memcmp(bytes + i + 1, "include", 7)));
        if (bytes[i] == '\\' && (!memcmp(bytes + i + 1, "lua", 3) ||
                                 (i + 8 <= length && !memcmp(bytes + i + 1, "command", 7) &&
                                  command_may_hold_lua(bytes, length, i))))
        {
            return true;
        }
    }
    return false;
}

/* One grant covers the book (LANGUAGE_12 §7, STATUS I2 (13)): the document's own bytes and every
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

/* The trust prompt's list (STATUS I2 (13)): each file of the bank that may hold Lua, as a JSON
 * array of paths; "" stands for the session's own file. */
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
    /* An untrusted document composes too, each Lua call a needs-trust stand-in (LANGUAGE_12
     * §9a, litryn_document_request.untrusted); facts, preflight and proof stay refused. */
    if (s->generation == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result frontend = litryn_live_frontend_prepare(s->live);
    if (frontend != LITRYN_OK)
    {
        return frontend;
    }
    if (litryn_live_syntax_problem_count(s->live))
    {
        const litryn_live_state state = litryn_live_get(s->live);
        *out = (litryn_live_report){.phase = LITRYN_LIVE_FRONTEND,
                                    .status = LITRYN_ERROR_INVALID_ARGUMENT,
                                    .epoch = state.epoch,
                                    .revision = state.revision};
        return LITRYN_OK;
    }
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
    if (!s || !story_id || !*story_id || strlen(story_id) >= LITRYN_PUBLISHING_ID_BYTES)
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
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, litryn_live_libraries(s->live), &use_list);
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

static litryn_result json_origin(const litryn_editor_session *s, litryn_u64 revision,
                                 litryn_vector *v, size_t cap, const char *name,
                                 litryn_authored_origin origin)
{
    size_t from = 0;
    size_t to = 0;
    /* In an included file (LANGUAGE_12 §7): its \\include here, and which file holds it. */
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
        r = json_put(&v, cap, "{\"available\":false,\"entries\":[],\"references\":[]}");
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
                char plain[LITRYN_SEMANTIC_TITLE_BYTES];
                r = json_text(&v, cap, plain, litryn_semantic_title_plain(e->title, plain));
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
            r = json_put(&v, cap, "]}");
        }
    }
    litryn_publishing_destroy(report.result);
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
    static const char *const keeps[] = {"none", "keep-with-next", "orphans", "widows"};
    static const char *const transitions[] = {"none",      "next-column",    "next-frame",
                                              "next-page", "next-left-page", "next-right-page"};
    static const char *const overset[] = {"region-ran-out", "line-taller-than-region", "flow-limit",
                                          "search-exhausted"};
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
    "composer",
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
};

static litryn_result explain_suppliers(const litryn_editor_session *s, litryn_u64 revision,
                                       const litryn_publishing_view *view,
                                       const litryn_live_paragraph_chain *c, litryn_vector *v,
                                       size_t cap)
{
    static const char *const scopes[] = {"engine", "document", "story", "named-style", "local"};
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
        for (size_t scope = 5; r == LITRYN_OK && scope-- > 0;)
        {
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
    /* Paragraph placement fields come from the named style, its bases, then the story
     * style's chain, and otherwise from the role or engine default. */
    comma = "";
    for (size_t f = 0; r == LITRYN_OK && f < LITRYN_PUBLISHING_PARAGRAPH_FIELDS; ++f)
    {
        size_t supplier = SIZE_MAX;
        size_t named = SIZE_MAX;
        for (size_t i = 0; c->named[0] && i < view->style_count; ++i)
        {
            named = !strcmp(view->styles[i].id, c->named) ? i : named;
        }
        const size_t roots[] = {named, view->stories[c->story].style};
        for (size_t root = 0; root < 2 && supplier == SIZE_MAX; ++root)
        {
            size_t depth = 0;
            for (size_t at = roots[root]; at != SIZE_MAX && depth < LITRYN_PUBLISHING_STYLE_DEPTH;
                 at = view->styles[at].base, ++depth)
            {
                if (view->styles[at].paragraph.specified & (1u << f))
                {
                    supplier = at;
                    break;
                }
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
    litryn_publishing_destroy(report.result);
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

/* Names and problem messages are closed ASCII alphabets except for the static messages, whose
 * only character needing an escape is the backslash and the quote. */
static litryn_result json_put_string(litryn_vector *out, size_t cap, const char *string)
{
    char text[8];
    litryn_result r = JSON_PUT("\"");
    for (const char *c = string; r == LITRYN_OK && *c; ++c)
    {
        r = JSON_PUT(*c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
    }
    return r == LITRYN_OK ? JSON_PUT("\"") : r;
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
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_library_declared_uses(s->allocator, litryn_live_source(s->live), entry.id,
                                         authored, bank, &use_list);
    }
    const litryn_library_use *uses = use_list.data;
    const size_t count = use_list.length;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(out, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("{\"trustRequired\":%s,\"luaFiles\":[",
                     session_authorized(s) ? "false" : "true");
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
        r = JSON_PUT("%s{\"library\":\"%s\",\"path\":\"%s\",\"status\":\"%s\",\"writable\":%s",
                     i ? "," : "", u->library, u->path, statuses[u->status],
                     u->pinned ? "false" : "true");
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
            if (r == LITRYN_OK && library.problem.outcome != LITRYN_LIBRARY_VALID)
            {
                r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":",
                             library.problem.line, library.problem.column);
                if (r == LITRYN_OK)
                {
                    r = json_put_string(out, cap, library.problem.message);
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
                r = JSON_PUT("%s\"%s.%s\"", k ? "," : "", u->library, declared.styles[k].id);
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
    /* The files the document includes (LANGUAGE_12 §7): each composed one, or the one that
     * stopped composition and why. */
    const litryn_library_book *book = litryn_live_book(s->live);
    const litryn_publishing_report *refused = litryn_live_book_refusal(s->live);
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("],\"includes\":[");
    }
    /* A refusal the graph locates in an included file: its own line and column there. */
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK && book && !refused)
    {
        r = litryn_editor_session_publishing(s, revision, &graph);
    }
    const litryn_library_include *located = graph.outcome != LITRYN_PUBLISHING_READY
                                                ? litryn_library_book_file(book, graph.origin)
                                                : NULL;
    for (size_t i = 0; r == LITRYN_OK && book && !refused && i < book->count; ++i)
    {
        r = JSON_PUT("%s{\"path\":\"%s\",\"status\":\"%s\"", i ? "," : "", book->files[i].path,
                     located == book->files + i ? "refused" : "ready");
        /* The book's main file, in an included file's session; a file another one includes. */
        const litryn_library_include *f = book->files + i;
        const litryn_library_include *parent = litryn_library_book_file(book, f->whole);
        if (r == LITRYN_OK && f->parent == LITRYN_AUTHORED_SPLICE_ROOT)
        {
            r = JSON_PUT(",\"book\":true");
        }
        else if (r == LITRYN_OK && parent)
        {
            r = JSON_PUT(",\"via\":\"%s\"", parent->path);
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
                r = json_put_string(out, cap,
                                    message ? message
                                    : graph.outcome == LITRYN_PUBLISHING_DUPLICATE
                                        ? "this id or name is already declared in the book"
                                        : "this declaration is refused");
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
    litryn_publishing_destroy(graph.result);
    if (r == LITRYN_OK && refused && refused->dependency.include && refused->dependency.path[0])
    {
        const litryn_publishing_dependency *d = &refused->dependency;
        r = JSON_PUT("{\"path\":\"%s\",\"status\":\"%s\"", d->path,
                     d->kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING ? "missing"
                     : d->kind == LITRYN_PUBLISHING_DEPENDENCY_PATH  ? "invalid-path"
                                                                     : "refused");
        if (r == LITRYN_OK && d->kind == LITRYN_PUBLISHING_DEPENDENCY_INCLUDED)
        {
            r = JSON_PUT(",\"problem\":{\"line\":%zu,\"column\":%zu,\"message\":", d->line,
                         d->column);
            if (r == LITRYN_OK)
            {
                r = json_put_string(out, cap, d->message);
            }
            if (r == LITRYN_OK && d->chain[0]) /* A cycle's files, in order. */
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
    if (r == LITRYN_OK)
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
            r = JSON_PUT("%s\"%s\"", i ? "," : "", path);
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
    if (r == LITRYN_OK)
    {
        r = JSON_PUT(",\"assets\":[");
    }
    for (size_t i = 0; r == LITRYN_OK && i < litryn_library_bank_asset_count(bank); ++i)
    {
        const litryn_library_asset asset = litryn_library_bank_asset_at(bank, i);
        /* A source that does not resolve reads nothing yet: keep the closure it may need. */
        bool used = !report.result;
        for (size_t k = 0; k < view.resource_count && !used; ++k)
        {
            used = !strcmp(view.resources[k].path, asset.path);
        }
        for (size_t k = 0; k < view.font_count && !used; ++k)
        {
            used = !strcmp(view.fonts[k].path, asset.path);
        }
        used = used || !strcmp(view.cmyk_profile, asset.path);
        char hex[65];
        for (size_t b = 0; b < 32; ++b)
        {
            (void)snprintf(hex + 2 * b, 3, "%02x", asset.digest[b]);
        }
        r = JSON_PUT("%s{\"path\":\"%s\",\"sha256\":\"%s\",\"size\":%zu,\"used\":%s", i ? "," : "",
                     asset.path, hex, asset.length, used ? "true" : "false");
        if (r == LITRYN_OK &&
            litryn_resource_path_valid((const unsigned char *)asset.path, strlen(asset.path)))
        {
            r = image_facts(s, revision, &asset, view.cmyk_profile[0] != 0, cap, out);
        }
        r = r == LITRYN_OK ? JSON_PUT("}") : r;
    }
    if (r == LITRYN_OK)
    {
        r = JSON_PUT("]");
    }
    if (r == LITRYN_OK && report.outcome == LITRYN_PUBLISHING_DEPENDENCY &&
        (report.dependency.asset ||
         (report.dependency.include &&
          report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_MISSING)))
    {
        r = JSON_PUT(",\"unresolved\":{\"path\":\"%s\",\"status\":\"%s\"}", report.dependency.path,
                     report.dependency.kind == LITRYN_PUBLISHING_DEPENDENCY_PIN ? "pin-differs"
                                                                                : "missing");
    }
    litryn_publishing_destroy(report.result);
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

litryn_result litryn_editor_session_proof(litryn_editor_session *s, litryn_u64 revision,
                                          litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                          litryn_vector *out)
{
    return s && session_authorized(s)
               ? litryn_live_proof(s->live, litryn_live_get(s->live).epoch, revision, publication,
                                   pdf, page, cap, out)
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

static void put_word(unsigned char *at, litryn_u64 value)
{
    for (size_t i = 0; i < 8; ++i)
    {
        at[i] = (unsigned char)(value >> (56 - 8 * i));
    }
}

/* A PDF/X-4 reason's or warning's place in this source as UTF-16 offsets, both SIZE_MAX where it
 * has none. */
static void pdfx_place(const litryn_editor_session *s, litryn_u64 current,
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

litryn_result litryn_editor_session_proof_pdfx(litryn_editor_session *s, litryn_u64 revision,
                                               litryn_u64 publication, int64_t time, size_t cap,
                                               litryn_vector *out)
{
    if (!s || !session_authorized(s) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_hint hints[64];
    litryn_authored_origin origins[64];
    litryn_publishing_warning warnings[64];
    uint32_t versions[64];
    size_t reasons = 0, warned = 0;
    litryn_vector file = {0};
    litryn_result r = litryn_live_proof_pdfx(s->live, litryn_live_get(s->live).epoch, revision,
                                             publication, time, hints, origins, 64, &reasons,
                                             warnings, versions, 64, &warned, cap, &file);
    const litryn_u64 current = litryn_live_get(s->live).revision;
    if (r == LITRYN_OK && !warned)
    {
        *out = file;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        /* The file after its warnings, each at its place in this source where it has one. */
        const size_t count = warned < 64 ? warned : 64, head = 16 + count * 32;
        unsigned char bytes[16 + 64 * 32] = "LTXW1";
        put_word(bytes + 8, (litryn_u64)count);
        for (size_t i = 0; i < count; ++i)
        {
            size_t from = SIZE_MAX, to = SIZE_MAX;
            pdfx_place(s, current, warnings[i].origin, &from, &to);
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
    if (r != LITRYN_ERROR_INVALID_ARGUMENT || !reasons)
    {
        return r;
    }
    /* The refusal, each reason at its place in this source where it has one. */
    const size_t count = reasons < 64 ? reasons : 64;
    unsigned char bytes[8 + 64 * 24] = "LTXR1";
    for (size_t i = 0; i < count; ++i)
    {
        size_t from = SIZE_MAX, to = SIZE_MAX;
        pdfx_place(s, current, origins[i], &from, &to);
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
