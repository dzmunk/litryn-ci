#include "language_server.h"
#include "json.h"
#include "language_workspace.h"
#include "litryn/version.h"
#include "platform.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The errors the protocol names. */
enum
{
    ERROR_PARSE = -32700,
    ERROR_REQUEST = -32600,
    ERROR_METHOD = -32601,
    ERROR_PARAMS = -32602,
    ERROR_INTERNAL = -32603,
    ERROR_NOT_INITIALIZED = -32002,
    ERROR_CANCELLED = -32800
};

/* A message read and not yet handled. */
typedef struct message
{
    litryn_vector bytes;
    litryn_json json;   /* Of `bytes`; without a value when they are not JSON, */
    int unread;         /* and why: the error to answer, zero for none. */
    size_t id, params;  /* LITRYN_JSON_NONE where it has none. */
    const char *method; /* Held in `text`; "" for none, as an answer to the server has. */
    litryn_held_text text;
    bool cancelled;
} message;

typedef struct server
{
    litryn_allocator base;
    const litryn_language_streams *streams;
    /* What works while nothing is asked gives up for want of memory as soon as something is. */
    bool idle, interrupted;
    bool untold;    /* Something was found out since the client was last told. */
    unsigned asked; /* Allocations since the input was last looked at. */
    litryn_language_workspace workspace;
    litryn_vector queue; /* message * */
    litryn_line_unit unit;
    litryn_language_client client;
    bool watches;  /* It can be asked to watch files. */
    bool versions; /* It reads the version a list of problems is of. */
    bool initialized;
    bool stopped; /* It answered `shutdown`. */
    bool ended;   /* The input is. */
    bool left;    /* The client said `exit`, or does not listen any more. */
} server;

/* How many allocations pass between two looks at the input: one look is a system call. */
#define LOOK_EVERY 64u

static void *server_allocate(void *user, size_t size, size_t alignment)
{
    server *s = user;
    if (s->idle && ++s->asked % LOOK_EVERY == 0 && s->streams->waiting(s->streams->user))
    {
        s->interrupted = true;
    }
    void *memory = NULL;
    return (s->idle && s->interrupted) ||
                   litryn_allocate(s->base, size, alignment, &memory) != LITRYN_OK
               ? NULL
               : memory;
}

static void server_release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_deallocate(((const server *)user)->base, memory, size, alignment);
}

static litryn_allocator allocator_of(server *s)
{
    return (litryn_allocator){s, server_allocate, server_release};
}

/* Sends the message `body`, of parts in all `count`. */
static bool send_parts(server *s, const char *const *parts, const size_t *lengths, size_t count)
{
    char header[64];
    size_t length = 0;
    for (size_t i = 0; i < count; ++i)
    {
        length += lengths[i];
    }
    const int n = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n", length);
    bool sent = s->streams->write(s->streams->user, header, (size_t)n);
    for (size_t i = 0; sent && i < count; ++i)
    {
        sent = !lengths[i] || s->streams->write(s->streams->user, parts[i], lengths[i]);
    }
    s->left |= !sent;
    return sent;
}

static bool send_text(server *s, const litryn_vector *text)
{
    const char *part = text->data;
    return send_parts(s, &part, &text->length, 1);
}

/* The bytes of a request's id as the client wrote them, `null` without one. */
static const char *id_of(const message *m, size_t *length)
{
    if (m->id == LITRYN_JSON_NONE)
    {
        *length = 4;
        return "null";
    }
    return litryn_json_written(&m->json, m->id, length);
}

/* Answers a request with an error; it takes no memory. */
static void refuse(server *s, const message *m, int code, const char *why)
{
    char number[16];
    size_t id = 0;
    const char *const parts[] = {"{\"jsonrpc\":\"2.0\",\"id\":",
                                 id_of(m, &id),
                                 ",\"error\":{\"code\":",
                                 number,
                                 ",\"message\":\"",
                                 why,
                                 "\"}}"};
    const int digits = snprintf(number, sizeof(number), "%d", code);
    const size_t lengths[] = {strlen(parts[0]), id,          strlen(parts[2]), (size_t)digits,
                              strlen(parts[4]), strlen(why), strlen(parts[6])};
    (void)send_parts(s, parts, lengths, sizeof(lengths) / sizeof(*lengths));
}

/* The start of an answer, up to its result, in a new text. */
static litryn_result begin_answer(server *s, const message *m, litryn_vector *text,
                                  litryn_json_writer *w)
{
    size_t length = 0;
    const char *id = id_of(m, &length);
    const litryn_result r = litryn_vector_init(text, allocator_of(s), 1, 1);
    *w = (litryn_json_writer){.out = text, .limit = SIZE_MAX, .status = r};
    (void)litryn_json_put(w, "{\"jsonrpc\":\"2.0\",\"id\":");
    (void)litryn_json_bytes(w, id, length);
    (void)litryn_json_put(w, ",\"result\":");
    return w->status;
}

/* Sends the answer `r` came of, or why there is none. */
static void end_answer(server *s, const message *m, litryn_vector *text, litryn_json_writer *w,
                       litryn_result r)
{
    (void)litryn_json_put(w, "}");
    r = r == LITRYN_OK ? w->status : r;
    if (r == LITRYN_OK)
    {
        (void)send_text(s, text);
    }
    else if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        refuse(s, m, ERROR_PARAMS, "the parameters are not what this method takes");
    }
    else
    {
        refuse(s, m, ERROR_INTERNAL,
               r == LITRYN_ERROR_OUT_OF_MEMORY ? "out of memory" : litryn_result_string(r));
    }
    litryn_vector_destroy(text);
}

/* Says something in the client's log, or (`show`) to its user. */
static void say(server *s, bool show, const char *what, const char *about)
{
    litryn_vector text = {0};
    litryn_json_writer w = {.out = &text,
                            .limit = SIZE_MAX,
                            .status = litryn_vector_init(&text, allocator_of(s), 1, 1)};
    (void)litryn_json_put(&w,
                          "{\"jsonrpc\":\"2.0\",\"method\":\"window/%s\",\"params\":"
                          "{\"type\":3,\"message\":\"",
                          show ? "showMessage" : "logMessage");
    (void)litryn_json_part(&w, about, strlen(about));
    (void)litryn_json_part(&w, what, strlen(what));
    if (litryn_json_put(&w, "\"}}") == LITRYN_OK)
    {
        (void)send_text(s, &text);
    }
    litryn_vector_destroy(&text);
}

static void message_destroy(server *s, message *m)
{
    litryn_json_destroy(&m->json);
    litryn_held_text_destroy(&m->text);
    litryn_vector_destroy(&m->bytes);
    litryn_deallocate(allocator_of(s), m, sizeof(*m), _Alignof(message));
}

/* A string value's text, held; NULL when the value is no string or holds a zero byte. */
static litryn_result hold_string(server *s, const litryn_json *json, size_t value,
                                 litryn_held_text *texts, const char **out)
{
    litryn_vector bytes = {0};
    *out = NULL;
    if (litryn_json_kind_of(json, value) != LITRYN_JSON_STRING)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_vector_init(&bytes, allocator_of(s), 1, 1);
    r = r == LITRYN_OK ? litryn_json_text(json, value, &bytes) : r;
    if (r == LITRYN_OK && !(bytes.length && memchr(bytes.data, 0, bytes.length)))
    {
        r = litryn_held_text_hold(texts, bytes.data, bytes.length, out);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Reads a message's body as the protocol has it. */
static litryn_result read_message(server *s, message *m)
{
    litryn_result r = litryn_json_read(allocator_of(s), m->bytes.data, m->bytes.length, &m->json);
    if (r != LITRYN_OK)
    {
        m->json = (litryn_json){0};
        m->unread = ERROR_PARSE;
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    const size_t method = litryn_json_member(&m->json, 0, "method");
    const size_t id = litryn_json_member(&m->json, 0, "id");
    const litryn_json_kind kind = litryn_json_kind_of(&m->json, id);
    m->params = litryn_json_member(&m->json, 0, "params");
    m->id = id != LITRYN_JSON_NONE && (kind == LITRYN_JSON_NUMBER || kind == LITRYN_JSON_STRING)
                ? id
                : LITRYN_JSON_NONE;
    const char *name = NULL;
    r = hold_string(s, &m->json, method, &m->text, &name);
    m->method = name ? name : "";
    const bool answer = method == LITRYN_JSON_NONE &&
                        (litryn_json_member(&m->json, 0, "result") != LITRYN_JSON_NONE ||
                         litryn_json_member(&m->json, 0, "error") != LITRYN_JSON_NONE);
    m->unread = (name || answer) &&
                        litryn_json_is(&m->json, litryn_json_member(&m->json, 0, "jsonrpc"), "2.0")
                    ? 0
                    : ERROR_REQUEST;
    return r;
}

static bool same_id(const message *a, const litryn_json *json, size_t id)
{
    size_t length = 0;
    size_t asked = 0;
    const char *own = id_of(a, &length);
    const char *other = litryn_json_written(json, id, &asked);
    return a->id != LITRYN_JSON_NONE && length == asked && !memcmp(own, other, length);
}

/* Marks the request a `$/cancelRequest` names, if it still waits. */
static void cancel(server *s, const message *cancelling)
{
    const size_t id = litryn_json_member(&cancelling->json, cancelling->params, "id");
    message **queue = s->queue.data;
    for (size_t i = 0; id != LITRYN_JSON_NONE && i < s->queue.length; ++i)
    {
        queue[i]->cancelled |= same_id(queue[i], &cancelling->json, id);
    }
}

/* A line of the fields before a message, in small letters and without its end, what of it `line`
 * has room for: false when the input ends. */
static bool read_line(server *s, char *line, size_t room)
{
    size_t length = 0;
    for (char c; s->streams->read(s->streams->user, &c, 1);)
    {
        if (c == '\n')
        {
            line[length - (length && line[length - 1] == '\r')] = 0;
            return true;
        }
        if (length + 1 < room)
        {
            line[length++] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
        }
    }
    return false;
}

/* Reads the fields before a message and the empty line after them: false when the input ends.
 * *known is whether they say how long it is. */
static bool read_header(server *s, size_t *length, bool *known)
{
    static const char field[] = "content-length:";
    char line[64];
    *length = 0;
    *known = false;
    while (read_line(s, line, sizeof(line)))
    {
        if (!line[0])
        {
            return true;
        }
        if (!strncmp(line, field, sizeof(field) - 1))
        {
            const char *digits = line + sizeof(field) - 1;
            digits += strspn(digits, " \t");
            *known = digits[0] >= '0' && digits[0] <= '9';
            *length = *known ? (size_t)strtoull(digits, NULL, 10) : 0;
        }
    }
    return false;
}

/* The next message, waited for, at the end of the queue; one that asks to cancel another is done
 * with at once. */
static void read_next(server *s)
{
    size_t length = 0;
    bool known = false;
    void *memory = NULL;
    if (!read_header(s, &length, &known))
    {
        s->ended = true;
        return;
    }
    litryn_result r = litryn_allocate(allocator_of(s), sizeof(message), _Alignof(message), &memory);
    message *m = memory;
    if (r == LITRYN_OK)
    {
        *m = (message){.id = LITRYN_JSON_NONE,
                       .params = LITRYN_JSON_NONE,
                       .method = "",
                       .unread = ERROR_PARSE};
        litryn_held_text_init(&m->text, allocator_of(s));
        r = litryn_vector_init(&m->bytes, allocator_of(s), 1, 1);
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&m->bytes, length) : r;
        r = r == LITRYN_OK ? litryn_vector_reserve(&s->queue, s->queue.length + 1) : r;
    }
    if (r != LITRYN_OK)
    {
        /* Without room for it, it goes by. */
        char passed[512];
        for (size_t left = length; left && !s->ended;)
        {
            const size_t n = left < sizeof(passed) ? left : sizeof(passed);
            s->ended = !s->streams->read(s->streams->user, passed, n);
            left -= n;
        }
    }
    else if (length)
    {
        s->ended = !s->streams->read(s->streams->user, m->bytes.data, length);
        m->bytes.length = s->ended ? 0 : length;
    }
    r = r == LITRYN_OK && !s->ended && known ? read_message(s, m) : r;
    if (r != LITRYN_OK && !s->ended)
    {
        const message unknown = {.id = LITRYN_JSON_NONE};
        refuse(s, m && m->json.values.length ? m : &unknown, ERROR_INTERNAL, "out of memory");
    }
    if (r == LITRYN_OK && !s->ended && strcmp(m->method, "$/cancelRequest") != 0)
    {
        (void)litryn_vector_push(&s->queue, &m, sizeof(message *));
        return;
    }
    if (r == LITRYN_OK && !s->ended)
    {
        cancel(s, m);
    }
    if (m)
    {
        message_destroy(s, m);
    }
}

/* The file a message is about, by its `textDocument`: *out NULL when it names none. */
static litryn_result named_file(server *s, message *m, litryn_language_file **out)
{
    const char *uri = NULL;
    const size_t document = litryn_json_member(&m->json, m->params, "textDocument");
    const litryn_result r =
        hold_string(s, &m->json, litryn_json_member(&m->json, document, "uri"), &m->text, &uri);
    *out = NULL;
    return r == LITRYN_OK && uri ? litryn_language_file_named(&s->workspace.files, uri, out) : r;
}

static size_t version_of(const message *m)
{
    size_t version = 0;
    (void)litryn_json_whole(
        &m->json,
        litryn_json_member(&m->json, litryn_json_member(&m->json, m->params, "textDocument"),
                           "version"),
        &version);
    return version;
}

static litryn_result did_open(server *s, message *m)
{
    const char *uri = NULL;
    const size_t document = litryn_json_member(&m->json, m->params, "textDocument");
    litryn_vector text = {0};
    litryn_result r =
        hold_string(s, &m->json, litryn_json_member(&m->json, document, "uri"), &m->text, &uri);
    r = r == LITRYN_OK ? litryn_vector_init(&text, allocator_of(s), 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_json_text(&m->json, litryn_json_member(&m->json, document, "text"), &text)
            : r;
    r = r == LITRYN_OK && !uri ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    r = r == LITRYN_OK ? litryn_language_workspace_open(&s->workspace, uri, text.data, text.length,
                                                        version_of(m))
                       : r;
    litryn_vector_destroy(&text);
    return r;
}

/* A change of a text as a client writes it, read as an edit of the text as it stands. */
typedef struct change
{
    litryn_line_place from, to;
    litryn_source_edit edit;
    bool exact; /* Its places are the edit's own, not past a line's end or within a character. */
} change;

static litryn_result read_change(server *s, message *m, size_t value,
                                 const litryn_language_document *d, change *out)
{
    const litryn_json *json = &m->json;
    const size_t range = litryn_json_member(json, value, "range");
    const size_t text = litryn_json_member(json, value, "text");
    litryn_vector bytes = {0};
    *out = (change){0};
    size_t end = litryn_source_length(d->source);
    litryn_result r = LITRYN_OK;
    if (range != LITRYN_JSON_NONE)
    {
        litryn_line_place from;
        litryn_line_place to;
        if (!litryn_language_read_place(json, litryn_json_member(json, range, "start"),
                                        &out->from) ||
            !litryn_language_read_place(json, litryn_json_member(json, range, "end"), &out->to))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = litryn_line_index_byte(&d->lines, d->source, s->unit, out->from, &out->edit.start);
        r = r == LITRYN_OK ? litryn_line_index_byte(&d->lines, d->source, s->unit, out->to, &end)
                           : r;
        r = r == LITRYN_OK && end < out->edit.start ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        r = r == LITRYN_OK
                ? litryn_line_index_place(&d->lines, d->source, s->unit, out->edit.start, &from)
                : r;
        r = r == LITRYN_OK ? litryn_line_index_place(&d->lines, d->source, s->unit, end, &to) : r;
        out->exact = r == LITRYN_OK && from.line == out->from.line &&
                     from.character == out->from.character && to.line == out->to.line &&
                     to.character == out->to.character;
    }
    out->edit.delete_length = end - out->edit.start;
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, allocator_of(s), 1, 1) : r;
    r = r == LITRYN_OK ? litryn_json_text(json, text, &bytes) : r;
    if (r == LITRYN_OK && bytes.length)
    {
        const char *held = NULL;
        r = litryn_held_text_hold(&m->text, bytes.data, bytes.length, &held);
        out->edit.insert = held;
        out->edit.insert_length = bytes.length;
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Whether `next`, made after `last`, stands wholly before it, so that both can be read as edits of
 * the text before either. */
static bool stands_before(const change *next, const change *last)
{
    return next->exact && last->exact &&
           (next->to.line < last->from.line ||
            (next->to.line == last->from.line && next->to.character <= last->from.character)) &&
           next->edit.start < last->edit.start;
}

/* Makes a client's changes, each of the text the one before it left. Those of many carets, which
 * come last one first, are one edit. */
static litryn_result change_text(server *s, message *m, litryn_language_file *file)
{
    const size_t changes = litryn_json_member(&m->json, m->params, "contentChanges");
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&edits, allocator_of(s), sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    size_t value = litryn_json_first(&m->json, changes);
    while (r == LITRYN_OK && value != LITRYN_JSON_NONE)
    {
        change last;
        change next;
        bool made = false;
        litryn_vector_clear(&edits);
        r = read_change(s, m, value, &file->text, &next);
        do
        {
            r = r == LITRYN_OK ? litryn_vector_push(&edits, &next.edit, sizeof(next.edit)) : r;
            last = next;
            value = litryn_json_next(&m->json, changes, value);
            r = r == LITRYN_OK && value != LITRYN_JSON_NONE
                    ? read_change(s, m, value, &file->text, &next)
                    : r;
        } while (r == LITRYN_OK && value != LITRYN_JSON_NONE && stands_before(&next, &last));
        litryn_source_edit *edit = edits.data;
        for (size_t i = 0; r == LITRYN_OK && i < edits.length / 2; ++i)
        {
            const litryn_source_edit other = edit[i];
            edit[i] = edit[edits.length - 1 - i];
            edit[edits.length - 1 - i] = other;
        }
        r = r == LITRYN_OK
                ? litryn_language_workspace_edit(&s->workspace, file, edit, edits.length, &made)
                : r;
        r = made ? LITRYN_OK : r; /* What is read of it is read again when there is room. */
    }
    litryn_vector_destroy(&edits);
    return r;
}

static litryn_result did_change(server *s, message *m)
{
    litryn_language_file *file = NULL;
    litryn_result r = named_file(s, m, &file);
    if (r != LITRYN_OK || !file || !file->open)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    r = change_text(s, m, file);
    if (r != LITRYN_OK)
    {
        /* The client's text is another by now. */
        litryn_language_workspace_close(&s->workspace, file);
        say(s, true,
            " is not followed any more, for a change of it could not be made: open it again",
            file->uri);
        return LITRYN_OK;
    }
    file->version = version_of(m);
    return r;
}

static litryn_result did_close(server *s, message *m)
{
    litryn_language_file *file = NULL;
    const litryn_result r = named_file(s, m, &file);
    if (r == LITRYN_OK && file && file->open)
    {
        litryn_language_workspace_close(&s->workspace, file);
    }
    return r;
}

/* The folders in an array of them. */
static litryn_result take_folders(server *s, message *m, size_t folders, bool open)
{
    litryn_result r = LITRYN_OK;
    for (size_t folder = litryn_json_first(&m->json, folders);
         r == LITRYN_OK && folder != LITRYN_JSON_NONE;
         folder = litryn_json_next(&m->json, folders, folder))
    {
        const char *uri = NULL;
        r = hold_string(s, &m->json, litryn_json_member(&m->json, folder, "uri"), &m->text, &uri);
        r = r == LITRYN_OK && uri ? litryn_language_workspace_folder(&s->workspace, uri, open) : r;
    }
    return r;
}

static litryn_result did_change_folders(server *s, message *m)
{
    const size_t event = litryn_json_member(&m->json, m->params, "event");
    const litryn_result r =
        take_folders(s, m, litryn_json_member(&m->json, event, "removed"), false);
    return r == LITRYN_OK ? take_folders(s, m, litryn_json_member(&m->json, event, "added"), true)
                          : r;
}

/* The settings: `main`, the main file of the document that open files are part of. */
static litryn_result take_settings(server *s, message *m, size_t settings)
{
    const char *main = NULL;
    const litryn_result r =
        hold_string(s, &m->json, litryn_json_member(&m->json, settings, "main"), &m->text, &main);
    return r == LITRYN_OK ? litryn_language_workspace_set_main(&s->workspace, main ? main : "") : r;
}

static litryn_result did_change_settings(server *s, message *m)
{
    return take_settings(s, m,
                         litryn_json_member(&m->json,
                                            litryn_json_member(&m->json, m->params, "settings"),
                                            "litryn"));
}

static litryn_result did_change_files(server *s, message *m)
{
    (void)m;
    litryn_language_workspace_look(&s->workspace);
    return LITRYN_OK;
}

/* The member at the end of a path of names, each in the one before. */
static size_t member_at(const litryn_json *json, size_t value, const char *const *names)
{
    for (; *names; ++names)
    {
        value = litryn_json_member(json, value, *names);
    }
    return value;
}

static bool is_true(const message *m, const char *const *names)
{
    return litryn_json_kind_of(&m->json, member_at(&m->json, m->params, names)) == LITRYN_JSON_TRUE;
}

/* Whether Markdown is among the formats the client lists at `path`. */
static bool offers_markdown(const message *m, const char *const *path)
{
    const size_t formats = member_at(&m->json, m->params, path);
    bool found = false;
    for (size_t value = litryn_json_first(&m->json, formats); value != LITRYN_JSON_NONE;
         value = litryn_json_next(&m->json, formats, value))
    {
        found = found || litryn_json_is(&m->json, value, "markdown");
    }
    return found;
}

static litryn_result initialize(server *s, message *m, litryn_json_writer *w)
{
    static const char *const encodings[] = {"capabilities", "general", "positionEncodings", NULL};
    static const char *const nested[] = {"capabilities", "textDocument", "documentSymbol",
                                         "hierarchicalDocumentSymbolSupport", NULL};
    static const char *const replaces[] = {"capabilities",   "textDocument",         "completion",
                                           "completionItem", "insertReplaceSupport", NULL};
    static const char *const described[] = {"capabilities",   "textDocument",        "completion",
                                            "completionItem", "labelDetailsSupport", NULL};
    static const char *const offer[] = {"capabilities",   "textDocument",        "completion",
                                        "completionItem", "documentationFormat", NULL};
    static const char *const call[] = {"capabilities",        "textDocument",
                                       "signatureHelp",       "signatureInformation",
                                       "documentationFormat", NULL};
    static const char *const name[] = {"capabilities", "textDocument", "hover", "contentFormat",
                                       NULL};
    static const char *const linked[] = {"capabilities", "textDocument", "definition",
                                         "linkSupport", NULL};
    static const char *const fixes[] = {"capabilities", "textDocument", "codeAction",
                                        "codeActionLiteralSupport", NULL};
    static const char *const versions[] = {"capabilities", "textDocument", "publishDiagnostics",
                                           "versionSupport", NULL};
    static const char *const watches[] = {"capabilities", "workspace", "didChangeWatchedFiles",
                                          "dynamicRegistration", NULL};
    const size_t offered = member_at(&m->json, m->params, encodings);
    for (size_t value = litryn_json_first(&m->json, offered); value != LITRYN_JSON_NONE;
         value = litryn_json_next(&m->json, offered, value))
    {
        s->unit = litryn_json_is(&m->json, value, "utf-8") ? LITRYN_LINE_UTF8 : s->unit;
    }
    s->client = (litryn_language_client){.nested = is_true(m, nested),
                                         .replaces = is_true(m, replaces),
                                         .described = is_true(m, described),
                                         .linked = is_true(m, linked),
                                         .marked_offer = offers_markdown(m, offer),
                                         .marked_call = offers_markdown(m, call),
                                         .marked_name = offers_markdown(m, name)};
    s->versions = is_true(m, versions);
    s->watches = is_true(m, watches);
    const size_t folders = litryn_json_member(&m->json, m->params, "workspaceFolders");
    const char *root = NULL;
    litryn_result r = take_folders(s, m, folders, true);
    if (r == LITRYN_OK && litryn_json_kind_of(&m->json, folders) != LITRYN_JSON_ARRAY)
    {
        r = hold_string(s, &m->json, litryn_json_member(&m->json, m->params, "rootUri"), &m->text,
                        &root);
        r = r == LITRYN_OK && root ? litryn_language_workspace_folder(&s->workspace, root, true)
                                   : r;
    }
    r = r == LITRYN_OK
            ? take_settings(s, m, litryn_json_member(&m->json, m->params, "initializationOptions"))
            : r;
    (void)litryn_json_put(
        w,
        "{\"capabilities\":{\"positionEncoding\":\"%s\",\"textDocumentSync\":"
        "{\"openClose\":true,\"change\":2,\"save\":true},\"documentSymbolProvider\":true,"
        "\"foldingRangeProvider\":true,\"hoverProvider\":true,\"definitionProvider\":true,"
        "%s"
        "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\",\":\"]},"
        "\"completionProvider\":{\"triggerCharacters\":"
        "[\"\\\\\",\"(\",\",\",\":\",\"\\\"\",\".\",\"/\"]},"
        "\"workspace\":{\"workspaceFolders\":"
        "{\"supported\":true,\"changeNotifications\":true}}},"
        "\"serverInfo\":{\"name\":\"litryn\",\"version\":\"%s\"}}",
        s->unit == LITRYN_LINE_UTF8 ? "utf-8" : "utf-16",
        /* What mends a problem is told as an edit, which not every client takes. */
        litryn_json_kind_of(&m->json, member_at(&m->json, m->params, fixes)) == LITRYN_JSON_OBJECT
            ? "\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},"
            : "",
        litryn_version_string());
    s->initialized = r == LITRYN_OK && w->status == LITRYN_OK;
    return r;
}

/* Asks the client to say when a file a document may name changes. */
static litryn_result initialized(server *s, message *m)
{
    static const char asks[] =
        "{\"jsonrpc\":\"2.0\",\"id\":\"watch\",\"method\":\"client/registerCapability\","
        "\"params\":{\"registrations\":[{\"id\":\"files\","
        "\"method\":\"workspace/didChangeWatchedFiles\",\"registerOptions\":{\"watchers\":"
        "[{\"globPattern\":\"**/*.{litryn,png,jpg,jpeg,tif,tiff,pdf,svg,ttf,otf,ttc,otc,icc,icm}\"}"
        "]}}]}}";
    (void)m;
    const char *part = asks;
    const size_t length = sizeof(asks) - 1;
    if (s->watches)
    {
        (void)send_parts(s, &part, &length, 1);
    }
    return LITRYN_OK;
}

/* Whom an answer of the service is about (litryn_language_host). */
typedef struct asked_about
{
    server *server;
    const litryn_language_file *file;
} asked_about;

static litryn_result document_of(const asked_about *about, litryn_language_project **out)
{
    bool news = false;
    const litryn_result r =
        litryn_language_workspace_document(&about->server->workspace, about->file, out, &news);
    about->server->untold |= news;
    return r;
}

static litryn_result names_of(void *user, const litryn_language_scope **out)
{
    const asked_about *about = user;
    litryn_language_project *project = NULL;
    const litryn_result r = document_of(about, &project);
    if (r == LITRYN_OK && project)
    {
        *out = litryn_language_project_names(project, about->file);
    }
    return r;
}

static litryn_result list_folder(void *user, const char *folder, litryn_vector *out)
{
    litryn_language_project *project = NULL;
    const litryn_result r = document_of(user, &project);
    return r == LITRYN_OK && project ? litryn_language_project_list(project, folder, out) : r;
}

static litryn_result text_at(void *user, const char *path, litryn_language_text *out)
{
    const asked_about *about = user;
    const litryn_language_document *own = &about->file->text;
    litryn_language_project *project = NULL;
    const litryn_result r = document_of(about, &project);
    if (r == LITRYN_OK && project)
    {
        *out = litryn_language_project_text(project, about->file, path);
    }
    else if (r == LITRYN_OK && !path[0])
    {
        *out = (litryn_language_text){.uri = about->file->uri,
                                      .source = own->source,
                                      .syntax = own->syntax,
                                      .authored = own->authored,
                                      .source_id = LITRYN_LANGUAGE_SOURCE,
                                      .lines = &own->lines};
    }
    return r;
}

static litryn_result graph_of(void *user, litryn_language_text *of, const litryn_publishing **out)
{
    litryn_language_project *project = NULL;
    const litryn_result r = document_of(user, &project);
    *out = r == LITRYN_OK && project ? litryn_language_project_graph(project, of) : NULL;
    return r;
}

/* A request the service answers, about an open file. */
static litryn_result ask_service(server *s, message *m, litryn_language_answer answer,
                                 litryn_json_writer *w)
{
    litryn_language_file *file = NULL;
    const litryn_result r = named_file(s, m, &file);
    if (r != LITRYN_OK || !file || !file->open)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    const litryn_language_document *text = &file->text;
    asked_about about = {s, file};
    const litryn_language_view view = {.allocator = allocator_of(s),
                                       .uri = file->uri,
                                       .source = text->source,
                                       .syntax = text->syntax,
                                       .authored = text->authored,
                                       .source_id = LITRYN_LANGUAGE_SOURCE,
                                       .lines = &text->lines,
                                       .unit = s->unit,
                                       .client = s->client,
                                       .host = {.user = &about,
                                                .names = names_of,
                                                .list = list_folder,
                                                .text = text_at,
                                                .graph = graph_of}};
    return text->syntax ? answer(&view, &m->json, m->params, w) : LITRYN_ERROR_OUT_OF_MEMORY;
}

static void answer_request(server *s, message *m)
{
    const bool initializes = !strcmp(m->method, "initialize");
    const bool stops = !strcmp(m->method, "shutdown");
    const litryn_language_answer answer = litryn_language_method(m->method);
    if (s->stopped || (initializes && s->initialized))
    {
        refuse(s, m, ERROR_REQUEST,
               s->stopped ? "the server was shut down" : "the server is initialized already");
    }
    else if (!s->initialized && !initializes)
    {
        refuse(s, m, ERROR_NOT_INITIALIZED, "the first request is `initialize`");
    }
    else if (m->cancelled)
    {
        refuse(s, m, ERROR_CANCELLED, "the request was cancelled");
    }
    else if (!initializes && !stops && !answer)
    {
        refuse(s, m, ERROR_METHOD, "the server has no such method");
    }
    else
    {
        litryn_vector text = {0};
        litryn_json_writer w;
        litryn_result r = begin_answer(s, m, &text, &w);
        s->stopped = stops;
        r = r != LITRYN_OK ? r
            : initializes  ? initialize(s, m, &w)
            : stops        ? litryn_json_put(&w, "null")
                           : ask_service(s, m, answer, &w);
        end_answer(s, m, &text, &w, r);
    }
}

static void take_notification(server *s, message *m)
{
    static const struct
    {
        const char *method;
        litryn_result (*take)(server *, message *);
    } known[] = {{"initialized", initialized},
                 {"textDocument/didOpen", did_open},
                 {"textDocument/didChange", did_change},
                 {"textDocument/didSave", did_change_files},
                 {"textDocument/didClose", did_close},
                 {"workspace/didChangeWatchedFiles", did_change_files},
                 {"workspace/didChangeWorkspaceFolders", did_change_folders},
                 {"workspace/didChangeConfiguration", did_change_settings}};

    if (!strcmp(m->method, "exit"))
    {
        s->left = true;
        return;
    }
    for (size_t i = 0; s->initialized && !s->stopped && i < sizeof(known) / sizeof(*known); ++i)
    {
        if (strcmp(known[i].method, m->method) != 0)
        {
            continue;
        }
        const litryn_result r = known[i].take(s, m);
        if (r != LITRYN_OK)
        {
            say(s, false,
                r == LITRYN_ERROR_OUT_OF_MEMORY ? ": out of memory"
                                                : ": the message could not be read",
                m->method);
        }
    }
}

static void handle(server *s, message *m)
{
    if (m->unread)
    {
        refuse(s, m, m->unread,
               m->unread == ERROR_PARSE ? "the message is not JSON" : "the message is no request");
    }
    else if (m->method[0] && m->id != LITRYN_JSON_NONE)
    {
        answer_request(s, m);
    }
    else if (m->method[0])
    {
        take_notification(s, m);
    }
}

/* Sends what is wrong with a file (litryn_language_teller). */
static litryn_result tell(void *user, const litryn_language_file *file, const void *list,
                          size_t length)
{
    server *s = user;
    litryn_vector text = {0};
    litryn_json_writer w = {.out = &text,
                            .limit = SIZE_MAX,
                            .status = litryn_vector_init(&text, allocator_of(s), 1, 1)};
    (void)litryn_json_put(&w, "{\"jsonrpc\":\"2.0\",\"method\":"
                              "\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    (void)litryn_json_quoted(&w, file->uri);
    if (s->versions && file->open)
    {
        (void)litryn_json_put(&w, ",\"version\":%zu", file->version);
    }
    (void)litryn_json_put(&w, ",\"diagnostics\":");
    (void)litryn_json_bytes(&w, list, length);
    if (litryn_json_put(&w, "}}") == LITRYN_OK)
    {
        (void)send_text(s, &text);
    }
    litryn_vector_destroy(&text);
    return w.status;
}

/* Tells the client what is wrong with its files by now, and once of each that may be part of a
 * document that is not found. */
static litryn_result tell_all(server *s)
{
    litryn_result r = litryn_language_workspace_tell(&s->workspace, s->unit, tell, s);
    size_t at = 0;
    for (const litryn_language_file *file;
         r == LITRYN_OK && (file = litryn_language_workspace_loose(&s->workspace, &at)) != NULL;)
    {
        say(s, true,
            " uses names it does not declare: if it is part of a larger document, open the main "
            "file of that one too, or name it in the setting `litryn.main`",
            file->path);
    }
    return r;
}

/* Finds out something more while nothing is asked: false when nothing is left, or there is no
 * memory for it. */
static bool work_idly(server *s)
{
    litryn_language_step step;
    s->idle = true;
    s->interrupted = false;
    litryn_result r = litryn_language_workspace_go_on(&s->workspace, &step);
    s->idle = false;
    s->untold |= r == LITRYN_OK && step == LITRYN_LANGUAGE_NEWS;
    if (r == LITRYN_OK && s->untold)
    {
        r = tell_all(s);
        s->untold = r != LITRYN_OK;
    }
    return s->interrupted || (r == LITRYN_OK && step != LITRYN_LANGUAGE_DONE);
}

static void serve(server *s)
{
    bool working = true; /* There may be something to find out while nothing is asked. */
    while (!s->left && (!s->ended || s->queue.length))
    {
        while (!s->ended &&
               ((!s->queue.length && !working) || s->streams->waiting(s->streams->user)))
        {
            read_next(s);
        }
        if (s->queue.length)
        {
            message **queue = s->queue.data;
            message *m = queue[0];
            memmove(queue, queue + 1, --s->queue.length * sizeof(message *));
            handle(s, m);
            message_destroy(s, m);
            working = true;
        }
        else if (!s->ended)
        {
            working = work_idly(s);
        }
    }
}

int litryn_language_server_run(litryn_allocator allocator, const litryn_language_streams *streams)
{
    server s = {.base = allocator, .streams = streams};
    litryn_result r =
        litryn_vector_init(&s.queue, allocator_of(&s), sizeof(message *), _Alignof(message *));
    r = r == LITRYN_OK ? litryn_language_workspace_init(&s.workspace, allocator_of(&s)) : r;
    if (r == LITRYN_OK)
    {
        serve(&s);
    }
    litryn_language_workspace_destroy(&s.workspace);
    message **queue = s.queue.data;
    for (size_t i = 0; i < s.queue.length; ++i)
    {
        message_destroy(&s, queue[i]);
    }
    litryn_vector_destroy(&s.queue);
    return s.stopped ? 0 : 1;
}

static const char help[] =
    "Usage: litryn lsp [--stdio]\n"
    "\n"
    "A language server for editors (Language Server Protocol 3.17) over standard input and\n"
    "output, which an editor starts by itself. It tells what is wrong with the documents that\n"
    "are open, as `litryn compile --check` does but for what only setting the pages finds;\n"
    "offers the commands, options, words, names and files that may stand at the caret; says what\n"
    "a name there is, where it is declared and what a call takes; and gives an outline and what\n"
    "of a document folds.\n"
    "\n"
    "It runs no Lua, and reads only the files a document names, in its main file's folder, and,\n"
    "to find the main file of a chapter opened by itself, the .litryn files beside it and in the\n"
    "folders above it, up to the one the editor has open.\n"
    "\n"
    "Setting: main, the main file of the document the open files are part of.\n";

/* Serves the client at standard input and output. */
#ifdef __EMSCRIPTEN__
static int serve_standard(void)
{
    fputs("litryn lsp needs the native litryn: this one cannot tell when input waits\n", stderr);
    return 2;
}
#else
static bool read_input(void *user, void *bytes, size_t length)
{
    (void)user;
    return fread(bytes, 1, length, stdin) == length;
}

static bool input_waits(void *user)
{
    (void)user;
    return litryn_platform_input_waiting(0) != 0;
}

static bool write_output(void *user, const void *bytes, size_t length)
{
    (void)user;
    return fwrite(bytes, 1, length, stdout) == length && !fflush(stdout);
}

static int serve_standard(void)
{
    static const litryn_language_streams streams = {NULL, read_input, input_waits, write_output};
    setvbuf(stdin, NULL, _IONBF, 0); /* What waits is what the system has. */
    return litryn_language_server_run(litryn_allocator_system(), &streams);
}
#endif

int litryn_language_command(int argc, char **argv)
{
    for (int i = 0; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--help"))
        {
            fputs(help, stdout);
            return 0;
        }
        /* The one way there is: some clients name it. */
        if (strcmp(argv[i], "--stdio") != 0)
        {
            fprintf(stderr, "litryn lsp: unknown option %s\nTry: litryn lsp --help\n", argv[i]);
            return 2;
        }
    }
    return serve_standard();
}
