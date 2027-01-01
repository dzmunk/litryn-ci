#ifndef LITRYN_TEST_MARKED_COMMANDS_H
#define LITRYN_TEST_MARKED_COMMANDS_H
/* A command as the editor gives it at what a text's marks select (test_marked_text.h), on the page
 * or in Source: what it writes and leaves selected, there and on the page, one Undo and one Redo;
 * or its refusal by name, by which nothing changed. */
#include "test_marked_text.h"

typedef struct marked_command
{
    litryn_editor_command given; /* On the page where it is format_visual. */
    const char *head;            /* What stands before the text, which opens its paginate. */
    const char *entry; /* Insert Reference: the exact call of a target that needs an id. */
    const char *before;
    const char *after;                /* NULL: refused, */
    litryn_live_edit_refusal refusal; /* for this, */
    unsigned problem;                 /* and the problem it would be, if given. */
    const char *read[2]; /* In the page's reading of what is selected before and after, if given. */
    const char *typed;   /* What an `x` typed on the page then leaves, if given, the marks at the
                          * places the page had selected before it. */
    const litryn_live_file *file; /* A command supplying a file with its text. */
} marked_command;

/* What a row does, false with the place of what it does not: the row is told then. */
#define STANDS(expression) \
    do \
    { \
        if (!(expression)) \
        { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); \
            return false; \
        } \
    } while (0)

/* What the document has selected as the page selects it; an empty text's one place is no byte's. */
static inline bool page_target(document *d, litryn_live_edit_target *out)
{
    const bool empty =
        litryn_editor_session_state(d->session).source_length == d->head + sizeof(closed) - 1;
    return empty ? caret_at(d->session, 0, out) : selected(d, out) || ends_selected(d, out);
}

/* `c` given at what the document has selected. */
static inline bool command_given(document *d, litryn_editor_command c,
                                 litryn_editor_receipt *receipt)
{
    const litryn_u64 revision = litryn_editor_session_state(d->session).revision;
    const litryn_source_projection *const units = d->session->projection;
    STANDS(ready(d->session) || !c.format_visual);
    STANDS(c.format_visual
               ? page_target(d, &c.target)
               : litryn_source_projection_to_utf16(units, revision, d->from, &c.from) ==
                         LITRYN_OK &&
                     litryn_source_projection_to_utf16(units, revision, d->to, &c.to) == LITRYN_OK);
    return execute(d, c, receipt);
}

/* Whether the paginate holds `want` and the receipt names what is selected in it, which `d` has
 * selected then; an empty text has one place, wherever a mark stands in it. */
static inline bool command_left(document *d, const litryn_editor_receipt *receipt,
                                const marked_text *want)
{
    const litryn_u64 revision = litryn_editor_session_state(d->session).revision;
    const litryn_source_projection *const units = d->session->projection;
    const bool found = receipt->has_selection &&
                       litryn_source_projection_to_byte(units, revision, receipt->selection_from,
                                                        &d->from) == LITRYN_OK &&
                       litryn_source_projection_to_byte(units, revision, receipt->selection_to,
                                                        &d->to) == LITRYN_OK &&
                       holds_text(d, want, want->length != 0);
    if (!found)
    {
        text_told(d, "writes");
    }
    return found;
}

/* Whether the page, once it shows the document again, has selected what `d` has. */
static inline bool page_selects(document *d)
{
    litryn_editor_command c = {.format_visual = true};
    litryn_editor_receipt receipt;
    STANDS(settled_selection(d->session, &c.target));
    c.revision = litryn_editor_session_state(d->session).revision;
    STANDS(litryn_editor_session_reveal(d->session, &c, &receipt) == LITRYN_OK &&
           receipt.status == LITRYN_OK);
    size_t from, to;
    const litryn_source_projection *const units = d->session->projection;
    STANDS(litryn_source_projection_to_byte(units, c.revision, receipt.selection_from, &from) ==
               LITRYN_OK &&
           litryn_source_projection_to_byte(units, c.revision, receipt.selection_to, &to) ==
               LITRYN_OK);
    if (from != d->from || to != d->to)
    {
        d->from = from;
        d->to = to;
        text_told(d, "the page selects");
        return false;
    }
    return true;
}

/* Whether an `x` typed at what the page has selected leaves `want`, whose marks stand there, and
 * one Undo takes it out again. */
static inline bool page_types(document *d, const char *want)
{
    static marked_text text;
    static const char x[] = "x";
    litryn_editor_command c = {.kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                               .text = x,
                               .length = 1};
    litryn_editor_receipt receipt;
    STANDS(marked_read(want, strlen(want), &text));
    d->from = d->head + text.from;
    d->to = d->head + text.to;
    STANDS(page_selects(d) && settled_selection(d->session, &c.target));
    STANDS(execute(d, c, &receipt) && receipt.status == LITRYN_OK && receipt.update.committed);
    if (!holds_text(d, &text, false))
    {
        text_told(d, "x typed leaves");
        return false;
    }
    STANDS(execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
           receipt.status == LITRYN_OK && ready(d->session));
    return true;
}

/* Whether the reading of what the document has selected on the page holds `said`. */
static inline bool selection_reads(document *d, const char *said)
{
    litryn_live_edit_target target;
    litryn_vector json;
    STANDS(page_target(d, &target));
    STANDS(paragraph_fields(d->session, target, 16384, &json) == LITRYN_OK &&
           litryn_vector_append(&json, "", 1) == LITRYN_OK);
    const bool holds = strstr(json.data, said) != NULL;
    litryn_vector_destroy(&json);
    return holds;
}

/* What `row` says of its command, one row. */
static inline bool marked_command_stands(const marked_command *row)
{
    static document d;
    static marked_text before, after;
    litryn_editor_receipt receipt;
    const bool page = row->given.format_visual;
    STANDS(marked_read(row->before, strlen(row->before), &before) &&
           document_open_after(&d, row->head, &before));
    /* A session opened cold runs none of the commands it declares. */
    const bool trusted = strstr(row->head, "\\command(") != NULL;
    STANDS(!page || !row->read[0] || selection_reads(&d, row->read[0]));
    const litryn_source_history_info history = litryn_editor_session_history(d.session);
    const litryn_u64 revision = litryn_editor_session_state(d.session).revision;
    litryn_editor_command command = row->given;
    if (row->entry)
    {
        const char *entry = strstr(before.bytes, row->entry);
        STANDS(entry && command.kind == LITRYN_EDITOR_REFERENCE);
        const size_t from = d.head + (size_t)(entry - before.bytes);
        STANDS(litryn_source_projection_to_utf16(d.session->projection, revision, from,
                                                 &command.reference.from) == LITRYN_OK &&
               litryn_source_projection_to_utf16(d.session->projection, revision,
                                                 from + strlen(row->entry),
                                                 &command.reference.to) == LITRYN_OK);
    }
    const litryn_u64 files = litryn_editor_session_files_generation(d.session);
    STANDS(command_given(&d, command, &receipt));
    if (row->file)
    {
        STANDS(litryn_editor_session_resource_count(d.session) == !!row->after &&
               (litryn_editor_session_files_generation(d.session) != files) == !!row->after);
    }
    const bool committed = receipt.update.committed;
    if (!row->after)
    {
        STANDS(receipt.status != LITRYN_OK && receipt.edit_refusal == (unsigned)row->refusal);
        STANDS(!row->problem || receipt.refusal_problem == row->problem);
        STANDS(!committed && holds_text(&d, &before, true));
    }
    else
    {
        STANDS(marked_read(row->after, strlen(row->after), &after));
        STANDS(receipt.status == LITRYN_OK && !receipt.edit_refusal &&
               committed != holds_text(&d, &before, false) && command_left(&d, &receipt, &after));
    }
    const litryn_source_history_info made = litryn_editor_session_history(d.session);
    STANDS(made.steps == history.steps + committed && made.cursor == history.cursor + committed &&
           (litryn_editor_session_state(d.session).revision == revision) == !committed);
    if (page && committed)
    {
        litryn_live_report report;
        const litryn_live_policy policy = document_policy();
        STANDS(litryn_editor_session_prepare(d.session, &report) == LITRYN_OK &&
               report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
               (trusted || equals_cold_with_file(d.session, &report, &policy, row->file)));
        STANDS(row->typed ? page_types(&d, row->typed) : page_selects(&d));
        STANDS(!row->read[1] || selection_reads(&d, row->read[1]));
    }
    else if (page && row->after)
    {
        /* Nothing was written: the page shows what is to be selected. */
        litryn_live_edit_target target;
        STANDS(selected(&d, &target));
    }
    for (size_t i = 0; committed && i < 2; ++i)
    {
        STANDS(execute(&d,
                       (litryn_editor_command){.kind = i ? LITRYN_EDITOR_REDO : LITRYN_EDITOR_UNDO},
                       &receipt) &&
               receipt.status == LITRYN_OK && receipt.update.committed);
        STANDS(command_left(&d, &receipt, i ? &after : &before));
    }
    return document_close(&d);
}

/* `row`, told where it does not stand. */
static inline bool marked_command_holds(const marked_command *row)
{
    const bool stands = marked_command_stands(row);
    if (!stands)
    {
        fprintf(stderr, "%s, before:\n%s\nafter:\n%s\n",
                row->given.format_visual ? "on the page" : "in Source", row->before,
                row->after ? row->after : "refused");
    }
    return stands;
}

/* `c` given in Source at the first `at` of the document `source`, with `c.to` UTF-16
 * units selected. It writes `after`, the caret before the first `to` there. With no memory for one
 * of its steps it leaves the document, its revision and its history as they were; `failures` counts
 * the steps. */
static inline bool marked_command_whole_or_not(const char *source, litryn_editor_command c,
                                               const char *at, const char *after, const char *to,
                                               size_t *failures)
{
    test_allocator_state memory = {0};
    const litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2611, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    c.revision = litryn_editor_session_state(session).revision;
    CHECK(litryn_source_projection_to_utf16(session->projection, c.revision,
                                            (size_t)(strstr(source, at) - source),
                                            &c.from) == LITRYN_OK);
    c.to += c.from;
    litryn_editor_receipt receipt = {0};
    const litryn_source_history_info history = litryn_editor_session_history(session);
    size_t failed = 0;
    const litryn_u64 files = litryn_editor_session_files_generation(session);
    for (bool done = false; !done; failed += !done)
    {
        const size_t failing = memory.attempts + failed + 1;
        memory.fail_on_attempt = failing;
        ++c.sequence;
        const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
        const bool reached = memory.attempts >= failing;
        memory.fail_on_attempt = 0;
        const litryn_source_history_info kept = litryn_editor_session_history(session);
        done = r == LITRYN_OK && receipt.status == LITRYN_OK;
        CHECK(done || (reached && !receipt.update.committed && bytes_are(session, source) &&
                       litryn_editor_session_files_generation(session) == files &&
                       !litryn_editor_session_resource_count(session) &&
                       litryn_editor_session_state(session).revision == c.revision &&
                       kept.steps == history.steps && kept.cursor == history.cursor));
    }
    CHECK(failed > 20 && receipt.update.committed && bytes_are(session, after));
    size_t left = 0;
    CHECK(receipt.has_selection && receipt.selection_from == receipt.selection_to &&
          litryn_source_projection_to_byte(session->projection,
                                           litryn_editor_session_state(session).revision,
                                           receipt.selection_from, &left) == LITRYN_OK &&
          left == (size_t)(strstr(after, to) - after));
    *failures += failed;
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}
#endif
