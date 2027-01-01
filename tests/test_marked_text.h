#ifndef LITRYN_TEST_MARKED_TEXT_H
#define LITRYN_TEST_MARKED_TEXT_H
/* The editor session's tests over texts written with marks: a text of one paginate with a selection
 * in it, open in a session. */
#include "editor_session_internal.h"
#include "test_editor_session.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* What a text of these tests stands in: it is not the document's first, and may call two commands,
 * each showing the text it is given, in the line or as paragraphs. */
static const char declared[] =
    "\\let(red: (r: 200, g: 0, b: 0), blue: (r: 0, g: 0, b: 200), green: (r: 0, g: 200, b: 0), "
    "grey: (r: 90, g: 90, b: 90))\n"
    "\\style(big, font-size: 20pt)\n"
    "\\style(heavy, font-weight: 700)\n"
    "\\style(light, font-weight: 300)\n"
    "\\style(small, tracking: 0.01em)\n"
    "\\style(term, italic: true)\n"
    "\\style(plain, font-weight: 400)\n"
    "\\style(mark, color: red, font-size: 18pt)\n"
    "\\document(font-family: \"EB Garamond\")\n"
    "\\command(marking, takes: inline){ return doc.forward(body) }\n"
    "\\command(boxed, takes: blocks, returns: blocks){ return doc.forward(body) }\n"
    "\\paginate(before){\nA text \\rectangle(width: 3mm, height: 2mm) before it.\n\nMore.\n}\n"
    "\\paginate(text){\n";
static const char closed[] = "\n}\n";

typedef struct marked_text
{
    char bytes[4096];
    size_t length, from, to; /* The selected words are [from, to). */
} marked_text;

/* A text as the tables of these tests write it: its selection between two marks (a caret: both at
 * its place), a sign for each line ending. */
static inline bool marked_read(const char *line, size_t length, marked_text *out)
{
    static const struct
    {
        const char *sign, *bytes;
    } signs[] = {{"‹", ""}, {"›", ""}, {"¶", "\n\n"}, {"⏎", "\n"}};

    *out = (marked_text){.from = SIZE_MAX, .to = SIZE_MAX};
    for (size_t at = 0; at < length;)
    {
        CHECK(out->length + 2 < sizeof(out->bytes));
        size_t k = 0;
        while (k < COUNT(signs) && strncmp(line + at, signs[k].sign, strlen(signs[k].sign)))
        {
            ++k;
        }
        if (k == COUNT(signs))
        {
            out->bytes[out->length++] = line[at++];
            continue;
        }
        *(k == 0 ? &out->from : k == 1 ? &out->to : &(size_t){0}) = out->length;
        memcpy(out->bytes + out->length, signs[k].bytes, strlen(signs[k].bytes));
        out->length += strlen(signs[k].bytes);
        at += strlen(signs[k].sign);
    }
    CHECK(out->from != SIZE_MAX && out->to != SIZE_MAX && out->from <= out->to);
    return true;
}

typedef struct document
{
    test_allocator_state memory;
    litryn_editor_session *session;
    size_t head;     /* The bytes before the text. */
    size_t from, to; /* The selected words in the source. */
    litryn_u64 sequence;
} document;

/* What a document is set under: code in its own family too. */
static inline litryn_live_policy document_policy(void)
{
    litryn_live_policy policy = session_policy();
    policy.document.baseline.code_family = LITRYN_PUBLICATION_CODE_FAMILY;
    return policy;
}

static inline bool execute(document *d, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    c.sequence = ++d->sequence;
    c.revision = litryn_editor_session_state(d->session).revision;
    CHECK(litryn_editor_session_execute(d->session, &c, receipt) == LITRYN_OK);
    return true;
}

/* A document of `text` alone, `before` it what opens its paginate. The commands that declares are
 * run: the document is trusted then. */
static inline bool document_open_after(document *d, const char *before, const marked_text *text)
{
    static char source[sizeof(declared) + sizeof(text->bytes) + sizeof(closed)];
    const size_t head = strlen(before);
    CHECK(head < sizeof(declared));
    memcpy(source, before, head);
    memcpy(source + head, text->bytes, text->length);
    memcpy(source + head + text->length, closed, sizeof(closed));
    *d = (document){.head = head, .from = head + text->from, .to = head + text->to};
    const litryn_live_policy policy = document_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&d->memory), 5210, &policy,
                                                  source, head + text->length + sizeof(closed) - 1,
                                                  NULL, 0, NULL, &d->session) == LITRYN_OK);
    litryn_editor_receipt trusted;
    CHECK(!strstr(before, "\\command(") ||
          (execute(d, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &trusted) &&
           trusted.status == LITRYN_OK));
    return true;
}

static inline bool document_open(document *d, const marked_text *text)
{
    return document_open_after(d, declared, text);
}

static inline bool document_close(document *d)
{
    litryn_editor_session_destroy(d->session);
    CHECK(!d->memory.live_count && !d->memory.metadata_error);
    return true;
}

/* The selected words as the page selects them, false where one selection cannot hold them (words in
 * two cells of a table). */
static inline bool selected(document *d, litryn_live_edit_target *out)
{
    const litryn_u64 revision = litryn_editor_session_state(d->session).revision;
    const litryn_source_projection *const units = d->session->projection;
    litryn_editor_command c = {.revision = revision};
    litryn_editor_receipt receipt;
    const bool found =
        ready(d->session) &&
        litryn_source_projection_to_utf16(units, revision, d->from, &c.from) == LITRYN_OK &&
        litryn_source_projection_to_utf16(units, revision, d->to, &c.to) == LITRYN_OK &&
        litryn_editor_session_reveal(d->session, &c, &receipt) == LITRYN_OK &&
        receipt.status == LITRYN_OK;
    *out = found ? receipt.reveal : (litryn_live_edit_target){0};
    return found;
}

/* The marks as the page selects from the caret at the one to the caret at the other, for what no
 * selection of Source is shown as: a break beside a paragraph, a line that shows nothing. */
static inline bool ends_selected(document *d, litryn_live_edit_target *out)
{
    const size_t places[2] = {d->from, d->to};
    litryn_live_edit_target ends[2];
    bool found = true;
    for (size_t i = 0; found && i < 2; ++i)
    {
        d->from = d->to = places[i];
        found = selected(d, &ends[i]);
    }
    d->from = places[0];
    d->to = places[1];
    *out = found ? ends[1] : (litryn_live_edit_target){0}; /* Of the pages shown last. */
    out->target = found ? ends[0].target : 0;
    out->anchor = found ? ends[0].anchor : 0;
    return found;
}

static inline bool step(document *d, litryn_editor_command_kind kind)
{
    litryn_editor_receipt receipt;
    CHECK(execute(d, (litryn_editor_command){.kind = kind}, &receipt) &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

/* Whether the paginate holds this text, its words selected. */
static inline bool holds_text(document *d, const marked_text *want, bool selection)
{
    size_t length;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    const size_t head = d->head;
    return length == head + want->length + sizeof(closed) - 1 &&
           !memcmp(bytes + head, want->bytes, want->length) &&
           (!selection || (d->from == head + want->from && d->to == head + want->to));
}

static inline void text_told(const document *d, const char *label)
{
    size_t length;
    const unsigned char *const bytes = litryn_editor_session_bytes(d->session, &length);
    fprintf(stderr, "  %s ", label);
    for (size_t i = d->head; i <= length - (sizeof(closed) - 1); ++i)
    {
        const bool line = i < length && bytes[i] == '\n';
        const bool last = i == length - (sizeof(closed) - 1);
        fprintf(stderr, "%s%s", i == d->from ? "‹" : "", i == d->to ? "›" : "");
        fprintf(stderr, last ? "\n" : line ? "⏎" : "%c", bytes[i]);
    }
}
#endif
