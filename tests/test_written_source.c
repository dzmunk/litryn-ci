/* The form of the source the editor writes (EDITING "Written source"): each row's keys and
 * commands, given one after another at the caret each leaves, write the bytes a person would, and
 * Undo gives the first ones back exactly. */
#include "test_editor_session.h"

/* A row's keys: text, typed a character at a time, and these. */
#define ENTER "\n"
#define BACKSPACE "\b"
#define DELETE "\177"
#define LIST "\001"
#define NUMBERED "\002"
#define QUOTE "\003"
#define LEADING "\004"    /* The paragraph's leading made 2.4em, */
#define NO_LEADING "\005" /* taken away again; */
#define RED "\006"        /* its colour, a record; */
#define NO_RED "\007"
#define STYLE "\013" /* The paragraph's style made `lead`. */

typedef struct written
{
    const char *source; /* `<>` at the caret, or `<<` and `>>` round the selection. */
    const char *keys;
    const char *expected;
} written;

static const written rows[] = {
#include "written_source_rows.h"
};

/* The marks taken out of a row's source: its bytes, and the selection's ends in them. */
static bool unmarked(const char *marked, char *out, size_t room, size_t ends[2])
{
    size_t n = 0;
    size_t found = 0;
    for (const char *p = marked; *p; ++p)
    {
        const bool open = p[0] == '<' && (p[1] == '<' || p[1] == '>');
        const bool close = p[0] == '>' && p[1] == '>';
        if (open || close)
        {
            ends[close] = n;
            ends[1] = n;
            found += p[1] == '>' && open ? 2 : 1;
            ++p;
            continue;
        }
        CHECK(n + 1 < room);
        out[n++] = *p;
    }
    out[n] = 0;
    CHECK(found == 2);
    return true;
}

static bool said(litryn_editor_session *session, size_t row, const char *what)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
    fprintf(stderr, "row %zu %s: ", row, what);
    for (size_t i = 0; i < length; ++i)
    {
        if (bytes[i] == '\n' || bytes[i] == '\r')
            fprintf(stderr, "\\%c", bytes[i] == '\n' ? 'n' : 'r');
        else
            fputc(bytes[i], stderr);
    }
    fputc('\n', stderr);
    return false;
}

static bool holds(litryn_editor_session *session, const char *expected)
{
    size_t length = 0;
    const void *bytes = litryn_editor_session_bytes(session, &length);
    return length == strlen(expected) && (!length || !memcmp(bytes, expected, length));
}

static bool send(litryn_editor_session *session, litryn_live_edit_target at, const char *key,
                 size_t length, litryn_u64 *sequence)
{
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = at,
                               .action = *key == '\n'     ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                         : *key == '\b'   ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                         : *key == '\177' ? LITRYN_LIVE_EDIT_DELETE_FORWARD
                                                          : LITRYN_LIVE_EDIT_REPLACE_RANGE};
    if (*key >= *LEADING && *key <= *NO_RED)
    {
        static const char red[] = "(r: 200, g: 0, b: 0)";
        const bool color = *key >= *RED;
        c.kind = LITRYN_EDITOR_PARAGRAPH_FIELDS;
        c.format_visual = true;
        c.furniture_field = LITRYN_LIVE_PARAGRAPH_SET;
        c.frame_fields = color ? 1 : 2;
        c.paragraph_field = LITRYN_PUBLISHING_LEADING;
        c.paragraph_inherit = *key == *NO_LEADING;
        c.paragraph_length = (litryn_quantity_length){{0, 1, false}, {12, 5, false}};
        c.property = (litryn_publishing_property_change){.field = LITRYN_PRESENTATION_COLOR,
                                                         .inherit = *key == *NO_RED};
        if (*key == *RED)
        {
            c.property.text = (const unsigned char *)red;
            c.property.length = sizeof(red) - 1;
        }
    }
    else if (*key == *STYLE)
    {
        c.kind = LITRYN_EDITOR_PARAGRAPH_STYLE;
        c.format_visual = true;
        c.style = "lead";
    }
    else if ((unsigned char)*key < 4)
    {
        c.kind = LITRYN_EDITOR_PARAGRAPH_KIND;
        c.format_visual = true;
        c.paragraph_kind = *key == *LIST       ? LITRYN_LIVE_KIND_LIST
                           : *key == *NUMBERED ? LITRYN_LIVE_KIND_NUMBERED
                                               : LITRYN_LIVE_KIND_QUOTE;
    }
    else if (*key != '\n' && *key != '\b' && *key != '\177')
    {
        c.typing = 1;
        c.text = key;
        c.length = length;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    return receipt.status == LITRYN_OK && receipt.update.committed;
}

/* The bytes as the Source pane counts them: a CRLF is one. */
static size_t unit(const char *bytes, size_t at)
{
    size_t n = at;
    for (size_t i = 0; i + 1 < at; ++i)
    {
        n -= bytes[i] == '\r' && bytes[i + 1] == '\n';
    }
    return n;
}

static bool row_written(size_t row)
{
    static char source[8192];
    size_t ends[2] = {0, 0};
    CHECK(unmarked(rows[row].source, source, sizeof(source), ends));
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 5210, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK &&
          ready(session));
    litryn_live_edit_target at, end;
    /* A body with no text has one caret, and no byte of its own to name it by. */
    if (!byte_stop(session, unit(source, ends[0]), &at))
    {
        if (ends[0] != ends[1] || !target_of(session, 0, 0, &at))
        {
            return said(session, row, "has no caret in");
        }
    }
    if (ends[1] != ends[0])
    {
        CHECK(byte_stop(session, unit(source, ends[1]), &end));
        at.focus = end.anchor;
    }
    litryn_u64 sequence = 1;
    for (const char *key = rows[row].keys; *key;)
    {
        size_t length = 1;
        while (((unsigned char)key[length] & 0xC0) == 0x80)
        {
            ++length;
        }
        if (!send(session, at, key, length, &sequence) || !ready(session))
        {
            return said(session, row, "stopped at");
        }
        key += length;
        if (!settled_selection(session, &at) && *key)
        {
            return said(session, row, "left no caret in");
        }
    }
    if (!holds(session, rows[row].expected))
    {
        return said(session, row, "wrote");
    }
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          equals_cold(session, &report));
    while (!holds(session, source))
    {
        const litryn_editor_command undo = {.sequence = sequence++,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK);
        if (receipt.status != LITRYN_OK || !receipt.update.committed)
        {
            return said(session, row, "undone to");
        }
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    bool passed = true;
    const size_t count = sizeof(rows) / sizeof(*rows);
    for (size_t row = 0; row < count; ++row)
    {
        passed = row_written(row) && passed;
    }
    litryn_font_opentype_destroy(session_native.fonts);
    passed = passed && !fonts.live_count;
    printf("%s written source: %zu rows\n", passed ? "PASS" : "FAIL", count);
    return passed ? 0 : 1;
}
