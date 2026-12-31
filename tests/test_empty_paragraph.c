/* A paragraph with nothing typed in it yet takes every setting one with text takes (EDITING
 * "Settings before any text"): at each empty place each setting is made, alone and after others,
 * and an x typed, which writes the bytes typing the x first and then making the settings writes;
 * where one refuses there, it does here, naming the same problem. Each state composes as cold, and
 * Undo gives the first bytes back exactly. A heading, a list or a quote asked for at Source's caret
 * there is what the page's gives, and stands. As the caret goes elsewhere with nothing typed, on
 * the page or in Source, what was set goes with its Undo steps, back to the last state that stands
 * by itself (`lasts`). */
#include "test_editor_session.h"

#define STYLES \
    "\\style(lead, font-size: 13pt)\n\\style(Body, base: basic, space-after: 6pt)\n" \
    "\\style(basic, font-family: \"Tinos\")\n\\document(style: basic)\n"
#define TEXT(x) STYLES "\\paginate(text){" x "}\n"
#define SHAPE "\\ellipse(anchor: free, x: 1in, y: 1in, width: 2in, height: 1in)"
#define TABLE(x) TEXT("\n\\table{\n  \\row{\\cell{A} | " x "}\n}\n")

/* `<>` where the caret stands. A \\block right under a list keeps its style in every row: with none
 * left, text there goes on from the paragraph round the list, while what is typed at the marker an
 * empty one leaves is a paragraph of its own. */
static const char *const places[] = {
    TEXT("\n<>\n"),
    TEXT("<>"),
    TEXT("\n\n<>\n\n"),
    TEXT("\n" SHAPE "<>\n"),
    TEXT(SHAPE "<>"),
    TEXT("\nOne\n\n<>\\blankline\n"),
    TEXT("One\n\n<>\\blankline\n\nTwo"),
    TEXT("\n<>\\blankline\n\nTwo\n"),
    TEXT("\r\nOne\r\n\r\n<>\\blankline\r\n"),
    TEXT("\n\\block(align: end){One\n\n<>\\blankline}\n"),
    TEXT("\n\\block(lead){One\n\n<>\\blankline}\n"),
    TEXT("\n\\block(leading: 2.4em){<>}\n"),
    TEXT("\nOne\n\n\\block(leading: 2.4em){<>}\n"),
    TEXT("\n\\block(Body){<>}\n"),
    TEXT("\n\\block(Body, leading: 2.4em, color: (r: 200, g: 0, b: 0)){<>}\n"),
    TEXT("\n\\block(leading: 2.4em){<>\\blankline}\n"),
    TEXT("\n\\block(stroke: black){<>}\n"),
    TEXT("\n\\block(stroke: black){One\n\n<>\\blankline}\n"),
    TEXT("\n\\heading{<>}\n"),
    TEXT("\n\\heading(intro, level: 2){<>}\n\nOne\n"),
    TEXT("\n\\block(align: end){\\heading{<>}}\n"),
    TEXT("\n\\quote{<>}\n"),
    TEXT("\n\\quote{One\n\n<>\\blankline}\n"),
    TEXT("\n\\list{\n  \\item{<>}\n}\n"),
    TEXT("\n\\list{\n  \\item{One}\n  \\item{<>}\n  \\item{Two}\n}\n"),
    TEXT("\n\\list(kind: numbered){\n  \\item{One}\n  \\item{<>}\n}\n"),
    TEXT("\n\\list{\n  \\item{One\n\n<>\\blankline}\n}\n"),
    TEXT("\n\\list{\n  \\item{One}\n}\n\n<>\\blankline\n"),
    TEXT("\n\\figure{\n\\group(width: 1in, height: 1in){\\rectangle(x: 0in, y: 0in, width: 1in, "
         "height: 1in)}\n\\caption{<>}\n}\n"),
    TABLE("\\cell{<>}"),
    TABLE("\\cell(align: end){<>}"),
    TABLE("\\cell{One\n\n<>\\blankline}"),
    TEXT("\nOne\\footnote{<>} two.\n"),
    TEXT("\nOne\\endnote{<>} two.\n\n\\endnotes\n"),
    TEXT("\n\\title{<>}\n\nOne\n"),
    STYLES "\\page{\n  \\frame(x: 1in, y: 1in, width: 3in, height: 3in){<>}\n}\n",
    STYLES "\\page{\n  \\frame(x: 1in, y: 1in, width: 3in, height: 3in){\n    <>\n  }\n}\n",
    STYLES "\\story(s, through: f){<>}\n\\page{\n  \\frame(f, x: 1in, y: 1in, width: 3in, "
           "height: 3in)\n}\n",
    STYLES "\\paginate(text, header: {<>}){\nOne\n}\n",
    TEXT("\n" SHAPE "\n\\block(leading: 2.4em){<>}\n"),
    TEXT("\nOne\n\n" SHAPE "\n\\block(leading: 2.4em){<>}\n"),
    TEXT("\nOne\n" SHAPE "\n\\block(leading: 2.4em){<>}\n"),
    TEXT("\n" SHAPE "\n" SHAPE " " SHAPE "\n\\list{\n  \\item{<>}\n}\n"),
    TEXT("\nOne\n\n\\list{\n  \\item(font-size: 14pt){<>}\n}\n\nTwo\n"),
    TEXT("\n\\list{\n  \\item{One\\list{\n    \\item{<>}\n  }}\n}\n"),
    TEXT("\n\\list{\n  \\item{\\list{\n    \\item{<>}\n  }}\n}\n"),
    TEXT("\n\\list{\n  \\item{ <> }\n  \\item{Two}\n}\n"),
    TEXT("\n\\quote{\\list{\n  \\item{<>}\n}}\n"),
    TABLE("\\cell{\\list{\n  \\item{<>}\n}}"),
    TEXT("\nOne\n<>\\blankline\nTwo\n"),
    TEXT("\nOne\n\\block(leading: 2.4em){<>}\nTwo\n"),
    TEXT("\nOne\n\\list{\n  \\item{<>}\n}\nTwo\n"),
    TEXT("\nOne\n\\quote{<>}\nTwo\n"),
    TEXT("\n\\list{\n  \\item{One}\n}\n\\block(Body, leading: 2.4em){<>}\n\\quote{Two}\n"),
    TEXT("\nOne\n\\list{\n  \\item{Two}\n}\n\\block(Body, leading: 2.4em){<>}\n"),
    TEXT("\n\\list{\n  \\item{\\block(leading: 2.4em){<>}}\n}\n"),
    TEXT("\n\\list{\n  \\item{One}\n  \\item{\\heading{<>}}\n}\n"),
    TEXT("\n\\list{\n  \\item{\\quote{One\n\n<>\\blankline}}\n}\n"),
    STYLES "\\paginate(text, footer: (first: {<>}, rest: {Kept})){\nOne\n}\n",
};

typedef enum setting
{
    LEADING,
    SPACE_AFTER,
    KEEP_TOGETHER,
    SIZE,
    FAMILY,
    WEIGHT,
    COLOR,
    ALIGN,
    HYPHENATE,
    FILL,
    BOX_ON,
    CLEAR,
    NO_STYLE,
    STYLE,
    NEW_STYLE,
    UPDATE_STYLE,
    HEADING,
    HEADING_2,
    LIST,
    NUMBERED,
    QUOTE,
    BODY,
    LEADING_OFF, /* The paragraph's own taken away. */
    SIZE_OFF,
    SETTINGS
} setting;

static const char *const names[SETTINGS] = {
    "leading",  "space after", "keep together", "size",         "family",      "weight",
    "colour",   "align",       "hyphenate",     "fill",         "box",         "clear",
    "no style", "style",       "new style",     "update style", "heading",     "heading 2",
    "list",     "numbered",    "quote",         "body text",    "leading off", "size off"};

/* Settings made one after another before anything is typed. */
#define STEPS 4

static const struct
{
    setting made[STEPS];
    size_t count;
} rows[] = {
    {{LEADING}, 1},
    {{SPACE_AFTER}, 1},
    {{KEEP_TOGETHER}, 1},
    {{SIZE}, 1},
    {{FAMILY}, 1},
    {{WEIGHT}, 1},
    {{COLOR}, 1},
    {{ALIGN}, 1},
    {{HYPHENATE}, 1},
    {{FILL}, 1},
    {{BOX_ON}, 1},
    {{CLEAR}, 1},
    {{NO_STYLE}, 1},
    {{STYLE}, 1},
    {{NEW_STYLE}, 1},
    {{UPDATE_STYLE}, 1},
    {{HEADING}, 1},
    {{HEADING_2}, 1},
    {{LIST}, 1},
    {{NUMBERED}, 1},
    {{QUOTE}, 1},
    {{BODY}, 1},
    {{LEADING_OFF}, 1},
    {{SIZE_OFF}, 1},
    {{LEADING, SIZE, COLOR, ALIGN}, 4},
    {{LEADING, LEADING_OFF}, 2},
    {{SIZE, SIZE_OFF}, 2},
    {{SIZE, LEADING, SIZE_OFF}, 3},
    {{SIZE, HEADING}, 2},
    {{HEADING, SIZE}, 2},
    {{STYLE, LEADING}, 2},
    {{LIST, SIZE}, 2},
    {{SIZE, LIST}, 2},
    {{QUOTE, LEADING}, 2},
    {{LEADING, QUOTE}, 2},
    {{LIST, LIST}, 2},
    {{SIZE, NEW_STYLE, LEADING}, 3},
    {{LIST, NUMBERED}, 2},
    {{NUMBERED, LEADING, NUMBERED}, 3},
    {{QUOTE, LIST}, 2},
    {{LIST, QUOTE}, 2},
    {{HEADING, LIST}, 2},
    {{HEADING, BODY}, 2},
    {{QUOTE, BODY}, 2},
    {{LEADING, LEADING_OFF, SIZE}, 3},
};

/* `what` set at the page's caret `at`, or with `source` at that place of the Source pane. */
static bool set(litryn_editor_session *session, litryn_live_edit_target at, const size_t *source,
                setting what, litryn_u64 *sequence, litryn_editor_receipt *receipt)
{
    static const char red[] = "(r: 200, g: 0, b: 0)";
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_PARAGRAPH_FIELDS,
                               .target = at,
                               .format_visual = !source,
                               .from = source ? *source : 0,
                               .to = source ? *source : 0,
                               .furniture_field = LITRYN_LIVE_PARAGRAPH_SET,
                               .paragraph_length = {{0, 1, false}, {0, 1, false}}};
    switch (what)
    {
        case LEADING:
        case LEADING_OFF:
        case SPACE_AFTER:
        case KEEP_TOGETHER:
            c.frame_fields = 2;
            c.paragraph_field = what == SPACE_AFTER     ? LITRYN_PUBLISHING_SPACE_AFTER
                                : what == KEEP_TOGETHER ? LITRYN_PUBLISHING_KEEP_TOGETHER
                                                        : LITRYN_PUBLISHING_LEADING;
            c.paragraph_choice = what == KEEP_TOGETHER;
            c.paragraph_inherit = what == LEADING_OFF;
            if (what == LEADING)
            {
                c.paragraph_length = (litryn_quantity_length){{0, 1, false}, {12, 5, false}};
            }
            else if (what == SPACE_AFTER)
            {
                c.paragraph_length = (litryn_quantity_length){{1, 8, false}, {0, 1, false}};
            }
            break;
        case SIZE:
        case SIZE_OFF:
            c.frame_fields = 1;
            c.property = (litryn_publishing_property_change){
                .field = LITRYN_PRESENTATION_SIZE,
                .inherit = what == SIZE_OFF,
                .size = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
            break;
        case FAMILY:
        case WEIGHT:
        case COLOR:
            c.frame_fields = 1;
            c.property.field = what == FAMILY   ? LITRYN_PRESENTATION_FAMILY
                               : what == WEIGHT ? LITRYN_PRESENTATION_STRONG
                                                : LITRYN_PRESENTATION_COLOR;
            c.property.text = (const unsigned char *)(what == FAMILY   ? "Tinos"
                                                      : what == WEIGHT ? "700"
                                                                       : red);
            c.property.length = strlen((const char *)c.property.text);
            break;
        case ALIGN:
        case HYPHENATE:
            c.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION;
            c.composition_field =
                what == ALIGN ? LITRYN_COMPOSITION_ALIGNMENT : LITRYN_COMPOSITION_HYPHENATION;
            c.composition_amount = what == ALIGN ? 2 : 1;
            break;
        case FILL:
            c.frame_fields = 3;
            c.frame_columns = 0;
            c.text = "black";
            c.length = 5;
            break;
        case BOX_ON:
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_BOX_ON;
            break;
        case CLEAR:
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_CLEAR;
            break;
        case NO_STYLE:
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_NO_STYLE;
            break;
        case NEW_STYLE:
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_NEW_STYLE;
            c.style = "Fresh";
            break;
        case UPDATE_STYLE:
            c.furniture_field = LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE;
            break;
        case STYLE:
            c.kind = LITRYN_EDITOR_PARAGRAPH_STYLE;
            c.style = "lead";
            break;
        default:
            c.kind = LITRYN_EDITOR_PARAGRAPH_KIND;
            c.level = what == HEADING_2 ? 2 : 1;
            c.paragraph_kind = what == LIST       ? LITRYN_LIVE_KIND_LIST
                               : what == NUMBERED ? LITRYN_LIVE_KIND_NUMBERED
                               : what == QUOTE    ? LITRYN_LIVE_KIND_QUOTE
                               : what == BODY     ? LITRYN_LIVE_KIND_BODY
                                                  : LITRYN_LIVE_KIND_HEADING;
            break;
    }
    return litryn_editor_session_execute(session, &c, receipt) == LITRYN_OK &&
           receipt->status == LITRYN_OK;
}

static bool typed(litryn_editor_session *session, litryn_live_edit_target at, litryn_u64 *sequence)
{
    const litryn_editor_command c = {.sequence = (*sequence)++,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .target = at,
                                     .action = LITRYN_LIVE_EDIT_REPLACE_RANGE,
                                     .typing = 1,
                                     .text = "x",
                                     .length = 1};
    litryn_editor_receipt receipt;
    return litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
           receipt.status == LITRYN_OK && receipt.update.committed;
}

/* Every step undone, which gives `source`. */
static bool undone(litryn_editor_session *session, const char *source, litryn_u64 *sequence)
{
    while (litryn_editor_session_history(session).cursor)
    {
        const litryn_editor_command undo = {.sequence = (*sequence)++,
                                            .revision =
                                                litryn_editor_session_state(session).revision,
                                            .kind = LITRYN_EDITOR_UNDO};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(session, &undo, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.update.committed);
    }
    return bytes_are(session, source);
}

/* The caret at a place, its source position in CRLFs counted once; a body with no text has one
 * caret, and no byte of its own to name it by. */
static bool caret(litryn_editor_session *session, size_t unit, litryn_live_edit_target *at)
{
    return ready(session) && (unit_stop(session, unit, at) || target_of(session, 0, 0, at));
}

static void print(const char *what, const char *bytes, size_t length)
{
    fprintf(stderr, "    %s: ", what);
    const char *const text = strstr(bytes, "\\document(style: basic)\n");
    for (size_t i = text ? (size_t)(text - bytes) + 24 : 0; i < length; ++i)
    {
        if (bytes[i] == '\n' || bytes[i] == '\r')
        {
            fprintf(stderr, "\\%c", bytes[i] == '\n' ? 'n' : 'r');
        }
        else
        {
            fputc(bytes[i], stderr);
        }
    }
    fputc('\n', stderr);
}

/* The states a row's settings gave, the one before the first of them first. */
typedef struct trail
{
    struct
    {
        char text[8192];
        setting by;
        size_t unit, at; /* Where it left the caret, CRLFs counted once, and in bytes. */
    } state[STEPS + 1];

    size_t count;
} trail;

static bool trail_add(trail *t, litryn_editor_session *session, setting by, size_t unit)
{
    size_t length = 0;
    const void *bytes = litryn_editor_session_bytes(session, &length);
    char *const text = t->state[t->count].text;
    CHECK(length < sizeof(t->state[0].text));
    memcpy(text, bytes, length);
    text[length] = 0;
    size_t at = unit;
    for (size_t i = 0; i < at && text[i]; ++i)
    {
        at += text[i] == '\r' && text[i + 1] == '\n';
    }
    t->state[t->count].by = by;
    t->state[t->count].unit = unit;
    t->state[t->count++].at = at;
    return true;
}

/* A row's settings made in order from the caret `at`; false at the first refused, `receipt` its.
 * With `out` the states they gave, else each is composed cold beside the session. */
static bool settle(litryn_editor_session *session, size_t row, trail *out,
                   litryn_live_edit_target *at, litryn_u64 *sequence,
                   litryn_editor_receipt *receipt, const char **wrong)
{
    for (size_t k = 0; k < rows[row].count; ++k)
    {
        if (!set(session, *at, NULL, rows[row].made[k], sequence, receipt))
        {
            return false;
        }
        litryn_live_report report;
        if (receipt->update.committed &&
            (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
             report.status != LITRYN_OK || (!out && !equals_cold(session, &report))))
        {
            *wrong = "does not compose";
        }
        else if (receipt->update.committed && !settled_selection(session, at))
        {
            *wrong = "leaves no caret";
        }
        else if (receipt->update.committed && out &&
                 !trail_add(out, session, rows[row].made[k], receipt->selection_from))
        {
            *wrong = "is too long";
        }
        if (*wrong)
        {
            return true;
        }
    }
    return true;
}

/* The one kind of setting a caret in Source gives itself: the others act where it stands on the
 * page. */
static bool all_kinds(size_t row)
{
    bool kinds = true;
    for (size_t k = 0; k < rows[row].count; ++k)
    {
        const setting what = rows[row].made[k];
        kinds = kinds && what >= HEADING && what <= BODY;
    }
    return kinds;
}

/* A row's kinds asked for at the Source pane's caret at `unit`: what differs from `t`, what the
 * page's gave, `taken` whether that took them all; NULL for nothing. */
static const char *from_source(litryn_editor_session *session, size_t row, const trail *t,
                               bool taken, size_t unit, litryn_u64 *sequence)
{
    size_t state = 0;
    for (size_t k = 0; k < rows[row].count; ++k)
    {
        litryn_editor_receipt receipt;
        const litryn_live_edit_target none = {0};
        if (!ready(session) || !set(session, none, &unit, rows[row].made[k], sequence, &receipt))
        {
            return taken ? "refuses in Source" : NULL;
        }
        if (receipt.update.committed)
        {
            size_t length = 0;
            const void *const bytes = litryn_editor_session_bytes(session, &length);
            ++state;
            if (state >= t->count || length != strlen(t->state[state].text) ||
                memcmp(bytes, t->state[state].text, length))
            {
                return "writes otherwise in Source";
            }
            if (receipt.selection_from != receipt.selection_to ||
                receipt.selection_from != t->state[state].unit)
            {
                return "leaves another caret in Source";
            }
            unit = receipt.selection_from;
        }
    }
    return !taken                                               ? "is taken in Source"
           : state + 1 != t->count                              ? "stops short in Source"
           : litryn_editor_session_history(session).provisional ? "goes though given in Source"
                                                                : NULL;
}

/* A call whose body holds the caret: its name, its options and its body start here. */
typedef struct open_call
{
    size_t name, options, body;
} open_call;

/* Those of `text` that hold `at`, the outermost first; how many. */
static size_t calls_at(const char *text, size_t at, open_call out[16])
{
    size_t depth = 0;
    for (size_t i = 0; i < at; ++i)
    {
        if (text[i] == '}' && depth)
        {
            --depth;
        }
        if (text[i] != '{' || depth == 16)
        {
            continue;
        }
        open_call c = {.options = i, .body = i + 1};
        for (size_t open = c.options && text[c.options - 1] == ')'; open;)
        {
            --c.options;
            open += c.options && text[c.options - 1] == ')';
            open -= text[c.options] == '(';
        }
        for (c.name = c.options; c.name && text[c.name - 1] != '\\'; --c.name)
        {
        }
        out[depth++] = c;
    }
    return depth;
}

static bool is_named(const char *text, const open_call *c, const char *name)
{
    return c->options - c->name == strlen(name) && !memcmp(text + c->name, name, strlen(name));
}

/* Whether the options of `c` hold `what`. */
static bool has_option(const char *text, const open_call *c, const char *what)
{
    const char *const found = strstr(text + c->options, what);
    return found && found < text + c->body;
}

/* Whether state `k` stands by itself (EDITING "Settings before any text"): the one the settings
 * began at; a style made or changed; a paragraph with a box, or that had one; one taken out of its
 * list, its quote, its heading or its title, or left with no \\block of its own; its list made
 * another kind with other text in it. */
static bool lasts(const trail *t, size_t k)
{
    static const char *const boxes[] = {"fill:", "stroke:", "corner:", "inset:", "box-width:"};
    const setting by = t->state[k].by;
    if (!k || by == NEW_STYLE || by == UPDATE_STYLE)
    {
        return true;
    }
    open_call calls[2][16];
    bool own[2] = {false, false}; /* All the innermost one holds is this paragraph. */
    size_t depth[2];
    for (size_t i = 0; i < 2; ++i)
    {
        const char *const text = t->state[k - i].text;
        size_t before = t->state[k - i].at;
        depth[i] = calls_at(text, before, calls[i]);
        CHECK(depth[i]);
        while (strchr(" \n\r", text[before - 1]))
        {
            --before;
        }
        const open_call *const inner = &calls[i][depth[i] - 1];
        own[i] = before == inner->body;
        for (size_t b = 0; own[i] && b < sizeof(boxes) / sizeof(*boxes); ++b)
        {
            if (has_option(text, inner, boxes[b]))
            {
                return true;
            }
        }
    }
    const char *const now = t->state[k].text, *const was = t->state[k - 1].text;
    const open_call *const inner = &calls[1][depth[1] - 1];
    for (size_t i = 0; (by == QUOTE || by == BODY) && i < depth[1]; ++i)
    {
        if (is_named(was, &calls[1][i], "quote") ||
            (by == BODY &&
             (is_named(was, &calls[1][i], "heading") || is_named(was, &calls[1][i], "title"))))
        {
            return true;
        }
    }
    /* The item it stands in, itself or in its own scopes there, `alone` where it is all that holds:
     * nothing between their braces and nothing after them. */
    const open_call *item = inner;
    bool alone = own[1];
    size_t after = t->state[k - 1].at;
    after += strncmp(was + after, "\\blankline", 10) ? 0 : 10;
    for (; is_named(was, item, "block") || is_named(was, item, "heading") ||
           is_named(was, item, "quote") || is_named(was, item, "title");
         --item)
    {
        alone = alone && item > calls[1] && item->name - 1 == item[-1].body && was[after] == '}';
        ++after;
        if (item == calls[1])
        {
            break;
        }
    }
    if ((by == LIST || by == NUMBERED) && is_named(was, item, "item"))
    {
        const open_call *const list = item - 1;
        size_t items = 0, within = 0;
        for (size_t i = list->body; was[i] != '}' || within; ++i)
        {
            within += was[i] == '{';
            within -= was[i] == '}';
            items += !within && !strncmp(was + i, "\\item", 5);
        }
        return has_option(was, list, "numbered") == (by == NUMBERED) || items > 1 || !alone;
    }
    const open_call *const left = &calls[0][depth[0] - 1];
    return own[1] && is_named(was, inner, "block") &&
           !(own[0] && (is_named(now, left, "block") || is_named(now, left, "heading")));
}

/* The caret's place now: that `target` of the page, else `unit` of the Source pane, SIZE_MAX for
 * none. */
static bool gone(litryn_editor_session *session, const litryn_live_edit_target *target, size_t unit,
                 litryn_u64 *sequence, litryn_editor_receipt *receipt)
{
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_PARAGRAPH_LEAVE,
                               .format_visual = target != NULL,
                               .from = unit,
                               .to = unit};
    c.target = target ? *target : c.target;
    return litryn_editor_session_execute(session, &c, receipt) == LITRYN_OK &&
           receipt->status == LITRYN_OK;
}

/* The place of `text`'s first "One", else "Two", in CRLFs counted once; SIZE_MAX without. */
static size_t other_text(const char *text)
{
    const char *found = strstr(text, "One");
    found = found ? found : strstr(text, "Two");
    size_t unit = found ? (size_t)(found - text) : SIZE_MAX;
    for (const char *c = text; found && c < found; ++c)
    {
        unit -= *c == '\r';
    }
    return unit;
}

/* The settings of `t` with the caret now at `at`, left with nothing typed: what is wrong then, NULL
 * for nothing. `*went` whether any went. */
static const char *left(litryn_editor_session *session, const trail *t, litryn_live_edit_target at,
                        litryn_u64 *sequence, bool *went)
{
    /* The state they go back to: the last that lasts, or gives bytes back that stood before it.
     * One that gives its own bytes back goes with those after it. */
    bool stands[STEPS + 1] = {true};
    size_t back = 0;
    const size_t newest = t->count - 1;
    for (size_t k = 1; k < t->count; ++k)
    {
        stands[k] = lasts(t, k);
        for (size_t i = 0; i < back; ++i)
        {
            stands[k] = stands[k] || (stands[i] && !strcmp(t->state[i].text, t->state[k].text));
        }
        stands[k] = stands[k] && strcmp(t->state[back].text, t->state[k].text) != 0;
        back = stands[k] ? k : back;
    }
    const litryn_source_history_info set = litryn_editor_session_history(session);
    *went = back != newest;
    if (set.provisional != *went)
    {
        return set.provisional ? "goes with the caret" : "stands though the caret goes";
    }
    /* Where it is, it stays, on the page and in Source. */
    litryn_editor_receipt receipt;
    if (!gone(session, &at, 0, sequence, &receipt) || receipt.update.committed ||
        !gone(session, NULL, t->state[newest].unit, sequence, &receipt) ||
        receipt.update.committed || litryn_editor_session_history(session).steps != set.steps)
    {
        return "goes with the caret still in it";
    }
    /* Elsewhere on the page, where other text stands; without any, on Source's first line or in no
     * text. */
    const size_t other = other_text(t->state[newest].text);
    litryn_live_edit_target elsewhere;
    const bool page = other != SIZE_MAX && unit_stop(session, other, &elsewhere);
    if (!gone(session, page ? &elsewhere : NULL, t->count % 2 ? SIZE_MAX : 0, sequence, &receipt))
    {
        return "leaving fails";
    }
    const litryn_source_history_info now = litryn_editor_session_history(session);
    size_t length = 0;
    const void *const bytes = litryn_editor_session_bytes(session, &length);
    if (length != strlen(t->state[back].text) || memcmp(bytes, t->state[back].text, length))
    {
        return "leaves other bytes";
    }
    if (now.cursor != back || now.steps != (*went ? back : set.steps) || now.provisional)
    {
        return "leaves its steps";
    }
    litryn_live_report report;
    if (receipt.update.committed && (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                                     report.status != LITRYN_OK || !equals_cold(session, &report)))
    {
        return "left, does not compose";
    }
    if (receipt.update.committed && page)
    {
        litryn_editor_command where = {.revision = litryn_editor_session_state(session).revision,
                                       .format_visual = true};
        if (!settled_selection(session, &where.target) ||
            litryn_editor_session_reveal(session, &where, &receipt) != LITRYN_OK ||
            receipt.selection_from != receipt.selection_to ||
            receipt.selection_from != other_text(t->state[back].text))
        {
            return "moves the caret";
        }
    }
    return NULL;
}

/* Every row at a place; `shown`, each one's outcome printed. */
static bool place_settings(size_t place, bool shown, size_t *made, size_t *refused, size_t *went)
{
    static char source[8192], first[8192];
    const char *const mark = strstr(places[place], "<>");
    CHECK(mark && strlen(places[place]) < sizeof(source));
    const size_t at = (size_t)(mark - places[place]);
    memcpy(source, places[place], at);
    strcpy(source + at, mark + 2);
    size_t unit = at;
    for (size_t i = 0; i + 1 < at; ++i)
    {
        unit -= source[i] == '\r' && source[i + 1] == '\n';
    }
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 5230, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_u64 sequence = 1;
    bool passed = true;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        litryn_live_edit_target target;
        litryn_editor_receipt before = {0}, after = {0};
        litryn_live_report report;
        size_t length = 0;
        if (!caret(session, unit, &target) || !typed(session, target, &sequence) ||
            !settled_selection(session, &target))
        {
            fprintf(stderr, "place %zu takes no text\n", place);
            print("at", places[place], strlen(places[place]));
            litryn_editor_session_destroy(session);
            return false;
        }
        const char *wrong = NULL, *text = NULL;
        const bool expected = settle(session, row, NULL, &target, &sequence, &after, &text);
        const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
        CHECK(length < sizeof(first));
        memcpy(first, bytes, length);
        first[length] = 0;
        CHECK(undone(session, source, &sequence) && caret(session, unit, &target));
        const bool taken = settle(session, row, NULL, &target, &sequence, &before, &wrong);
        bytes = (const char *)litryn_editor_session_bytes(session, &length);
        wrong = taken != expected ? taken ? "is taken" : "refuses"
                : before.refusal_problem != after.refusal_problem ||
                        before.edit_refusal != after.edit_refusal
                    ? "names another problem"
                    : wrong;
        if (!wrong && !taken && rows[row].count == 1 &&
            (length != strlen(source) || memcmp(bytes, source, length)))
        {
            wrong = "refused, writes";
        }
        if (!wrong && taken)
        {
            wrong = typed(session, target, &sequence) ? NULL : "takes no text";
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            wrong = !wrong && (length != strlen(first) || memcmp(bytes, first, length))
                        ? "writes otherwise"
                        : wrong;
            wrong = !wrong && (litryn_editor_session_prepare(session, &report) != LITRYN_OK ||
                               report.status != LITRYN_OK || !equals_cold(session, &report))
                        ? "typed in, does not compose"
                        : wrong;
        }
        wrong = wrong ? wrong : text;
        passed = passed && !wrong;
        if (wrong || shown)
        {
            fprintf(stderr, "place %zu,", place);
            for (size_t k = 0; k < rows[row].count; ++k)
            {
                fprintf(stderr, " %s", names[rows[row].made[k]]);
            }
            fprintf(stderr, " %s (reasons %d %d, problems %u %u)\n",
                    wrong   ? wrong
                    : taken ? "made"
                            : "refused",
                    (int)before.format.reason, (int)after.format.reason, before.refusal_problem,
                    after.refusal_problem);
            print("at", places[place], strlen(places[place]));
            print("before text", bytes, length);
            print("after text", first, strlen(first));
        }
        *made += taken;
        *refused += !taken;
        CHECK(undone(session, source, &sequence));
        static trail states;
        bool some = false;
        states.count = 0;
        wrong = NULL;
        CHECK(caret(session, unit, &target) && trail_add(&states, session, SETTINGS, unit));
        const bool again = settle(session, row, &states, &target, &sequence, &before, &wrong);
        wrong = again != taken    ? "is not taken again"
                : !wrong && taken ? left(session, &states, target, &sequence, &some)
                                  : wrong;
        *went += some;
        CHECK(undone(session, source, &sequence) && ready(session));
        if (!wrong && all_kinds(row) && unit_stop(session, unit, &target))
        {
            wrong = from_source(session, row, &states, taken, unit, &sequence);
        }
        passed = passed && !wrong;
        if (wrong)
        {
            bytes = (const char *)litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "place %zu,", place);
            for (size_t k = 0; k < rows[row].count; ++k)
            {
                fprintf(stderr, " %s", names[rows[row].made[k]]);
            }
            fprintf(stderr, " %s\n", wrong);
            print("at", places[place], strlen(places[place]));
            print("now", bytes, length);
            for (size_t k = 0; k < states.count; ++k)
            {
                print(lasts(&states, k) ? "lasts" : "state", states.state[k].text,
                      strlen(states.state[k].text));
            }
        }
        CHECK(undone(session, source, &sequence));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return passed;
}

/* What was set goes as the caret comes to any other place of the page: a reference's, a note's, a
 * number's, a link's, a caption's, text a command passes on. A place of an older page, or of none,
 * is refused. */
static bool left_anywhere(void)
{
    static const char marked[] =
        "\\command(note, takes: inline, returns: inline){ return doc.content{'Note: ', "
        "doc.forward(body), ' end'} }\n" TEXT(
            "\n\\contents\n\n\\heading(first){Start}\n\nSee \\ref(first, show: title) on "
            "\\page-number.\\footnote{Low}\n\n<>\\blankline\n\n\\list(kind: numbered){\n  "
            "\\item{Two}\n}\n\n\\verb{a b} \\link(\"https://a.example\"){a site}\n\n"
            "\\note{Noted}\n\n\\figure{\\group(width: 1in, height: 1in){\\rectangle(x: 0in, "
            "y: 0in, width: 1in, height: 1in)}\n\\caption{Low}}\n\nEnd\\endnote{e}\n\n"
            "\\endnotes\n");
    const size_t unit = (size_t)(strstr(marked, "<>") - marked);
    char source[sizeof(marked)];
    memcpy(source, marked, unit);
    strcpy(source + unit, marked + unit + 2);
    litryn_live_policy policy = session_policy();
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 5231, &policy,
                                                  source, strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_u64 sequence = 1;
    const litryn_editor_command trust = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    size_t stays = 0, leaves = 0;
    for (size_t stop = 0, stops = 1; stop < stops; ++stop)
    {
        litryn_live_edit_target at, before, there;
        litryn_live_snapshot snap;
        litryn_native_edit_view shown;
        CHECK(caret(session, unit, &before) &&
              set(session, before, NULL, SIZE, &sequence, &receipt) && receipt.update.committed &&
              settled_selection(session, &at) &&
              litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &shown) == LITRYN_OK);
        stops = shown.count * 2;
        const size_t steps = litryn_editor_session_history(session).steps;
        if (target_of(session, stop, stop, &there)) /* An empty line has one place, not two. */
        {
            litryn_live_edit_target none = there;
            none.anchor = none.focus = stops;
            CHECK(!gone(session, &before, 0, &sequence, &receipt) &&
                  !gone(session, &none, 0, &sequence, &receipt) && !receipt.update.committed &&
                  litryn_editor_session_history(session).steps == steps);
            CHECK(gone(session, &there, 0, &sequence, &receipt));
            const bool own = there.target == at.target;
            CHECK(receipt.update.committed == !own && (own || bytes_are(session, source)) &&
                  litryn_editor_session_history(session).steps == (own ? steps : 0));
            stays += own;
            leaves += !own;
        }
        CHECK(undone(session, source, &sequence));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && stays == 1 && leaves > 90);
    return true;
}

/* Every place, with `--shard K/N` every Nth from the Kth, or with a number only that one, its rows'
 * outcomes printed. */
int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    bool passed = true;
    size_t made = 0, refused = 0, went = 0, shard = 1, shards = 1, tried = 0;
    const size_t count = sizeof(places) / sizeof(*places);
    const bool sharded = argc == 3 && !strcmp(argv[1], "--shard") &&
                         sscanf(argv[2], "%zu/%zu", &shard, &shards) == 2 && shards;
    const size_t only = argc > 1 && !sharded ? (size_t)strtoul(argv[1], NULL, 10) : count;
    for (size_t place = 0; place < count; ++place)
    {
        if (only < count ? place == only : place % shards == shard - 1)
        {
            ++tried;
            passed = place_settings(place, only < count, &made, &refused, &went) && passed;
        }
    }
    passed = (only < count || shard > 1 || left_anywhere()) && passed;
    litryn_font_opentype_destroy(session_native.fonts);
    passed = passed && !fonts.live_count;
    printf("%s settings before any text: %zu places, %zu made, %zu refused as with text, %zu gone "
           "with the caret\n",
           passed ? "PASS" : "FAIL", tried, made, refused, went);
    return passed ? 0 : 1;
}
