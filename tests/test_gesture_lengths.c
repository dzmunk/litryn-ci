/* What a drag, a resize and an arrow key write (PUBLISHING "Lengths written"), in a paginate's text
 * and on a page: the unit the call uses, a whole step of it, and no other length of the call. Undo
 * gives the first bytes back, and so does the arrow key back. */
#include "test_editor_session.h"

/* What is done to the object. */
typedef enum gesture
{
    MOVED,
    PRESSED, /* An arrow key, moving it. */
    SIZED    /* Its lower right corner dragged. */
} gesture;

typedef struct row
{
    gesture gesture;
    double across, down;  /* In inches, read to a gesture's step (LITRYN_LIVE_STEPS). */
    const char *call;     /* It, after `anchor: free, ` in text. */
    const char *expected; /* It as it then reads, NULL where no object stands to be moved. */
} row;

/* A sixty-fourth of an inch, an arrow key's distance; an eighth with Shift. */
#define KEY 0.015625
#define FAR 0.125

#define RECT(options) "\\rectangle(" options ")"
#define GROUP(options) "\\group(" options "){\\rectangle(width: 1in, height: 1in, fill: red)}"
#define PICTURE(options) "\\image(\"images/dot.png\", " options ")"
#define INCHES(x, y) RECT("x: " x ", y: " y ", width: 0.5in, height: 0.5in")

/* Read alike in text and on a page. */
static const row everywhere[] = {
    /* Inches. */
    {MOVED, 0.339, -0.003, INCHES("1in", "0.2in"), INCHES("1.34in", "0.2in")},
    {PRESSED, KEY, 0, INCHES("1.34in", "0.2in"), INCHES("1.36in", "0.2in")},
    {PRESSED, -FAR, 0, INCHES("1.34in", "0.2in"), INCHES("1.21in", "0.2in")},
    {SIZED, 0.196, 0.001, INCHES("1in", "0.2in"),
     RECT("x: 1in, y: 0.2in, width: 0.7in, height: 0.5in")},
    /* Millimetres. */
    {MOVED, 0.098, 0.059, RECT("x: 30mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 32.5mm, y: 6.5mm, width: 12mm, height: 12mm")},
    {PRESSED, KEY, 0, RECT("x: 86.5mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 87mm, y: 5mm, width: 12mm, height: 12mm")},
    {PRESSED, 0, FAR, RECT("x: 30mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 30mm, y: 8mm, width: 12mm, height: 12mm")},
    {SIZED, 0.098, -0.098, RECT("x: 30mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 30mm, y: 5mm, width: 14.5mm, height: 9.5mm")},
    /* Centimetres and picas. */
    {MOVED, 0.098, 0, RECT("x: 3cm, y: 0.5cm, width: 1.2cm, height: 1.2cm"),
     RECT("x: 3.25cm, y: 0.5cm, width: 1.2cm, height: 1.2cm")},
    {PRESSED, KEY, 0, RECT("x: 3cm, y: 0.5cm, width: 1.2cm, height: 1.2cm"),
     RECT("x: 3.05cm, y: 0.5cm, width: 1.2cm, height: 1.2cm")},
    {SIZED, 0.098, 0, RECT("x: 3cm, y: 0.5cm, width: 1.2cm, height: 1.2cm"),
     RECT("x: 3cm, y: 0.5cm, width: 1.45cm, height: 1.2cm")},
    {MOVED, 0.098, 0, RECT("x: 6pc, y: 1pc, width: 3pc, height: 3pc"),
     RECT("x: 6.6pc, y: 1pc, width: 3pc, height: 3pc")},
    {PRESSED, -KEY, 0, RECT("x: 6pc, y: 1pc, width: 3pc, height: 3pc"),
     RECT("x: 5.9pc, y: 1pc, width: 3pc, height: 3pc")},
    /* Points. */
    {MOVED, 0.098, 0.005, RECT("x: 90pt, y: 14pt, width: 36pt, height: 36pt"),
     RECT("x: 97pt, y: 14pt, width: 36pt, height: 36pt")},
    {PRESSED, KEY, 0, RECT("x: 90pt, y: 14pt, width: 36pt, height: 36pt"),
     RECT("x: 91pt, y: 14pt, width: 36pt, height: 36pt")},
    {PRESSED, 0, -FAR, RECT("x: 90pt, y: 14pt, width: 36pt, height: 36pt"),
     RECT("x: 90pt, y: 5pt, width: 36pt, height: 36pt")},
    {SIZED, 0.098, 0.098, RECT("x: 90pt, y: 14pt, width: 36pt, height: 36pt"),
     RECT("x: 90pt, y: 14pt, width: 43pt, height: 43pt")},
    /* Each length its own unit, where a call mixes them. */
    {MOVED, 0.098, 0.098, RECT("x: 90pt, y: 0.2in, width: 12mm, height: 12mm"),
     RECT("x: 97pt, y: 0.3in, width: 12mm, height: 12mm")},
    {SIZED, 0.098, 0.098, RECT("x: 90pt, y: 0.2in, width: 12mm, height: 0.5in"),
     RECT("x: 90pt, y: 0.2in, width: 14.5mm, height: 0.6in")},
    /* What does not move stays as it is written, or unwritten; a new `y` follows `x`. */
    {MOVED, 0.098, 0, RECT("x: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 7.5mm, width: 12mm, height: 12mm")},
    {MOVED, 0, 0.098, GROUP("x: 1in / 3, y: 5mm"), GROUP("x: 1in / 3, y: 7.5mm")},
    /* A value between two steps: a key keeps its place there, a drag goes to one. */
    {PRESSED, KEY, 0, RECT("x: 30.2mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 30.7mm, y: 5mm, width: 12mm, height: 12mm")},
    {MOVED, 0.098, 0, RECT("x: 30.2mm, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 32.5mm, y: 5mm, width: 12mm, height: 12mm")},
    /* Less than half a step is where it was: nothing is written. */
    {MOVED, 0.004, -0.004, INCHES("1in", "0.2in"), INCHES("1in", "0.2in")},
    {SIZED, 0.009, 0, RECT("x: 30mm, y: 5mm, width: 12.2mm, height: 12mm"),
     RECT("x: 30mm, y: 5mm, width: 12.2mm, height: 12mm")},
    {PRESSED, 0, KEY, GROUP("x: 20mm, y: 5mm"), GROUP("x: 20mm, y: 5.5mm")},
};

/* In text alone: a call that writes no length, whose first are in points. */
static const row in_text[] = {
    {MOVED, 0.098, 0.098, GROUP("rotation: 10deg"), GROUP("rotation: 10deg, x: 7pt, y: 7pt")},
    /* An object's place takes no em (LANGUAGE): one so written is a problem shown as its source, no
     * object of the page. */
    {MOVED, 0, 0.059, RECT("x: 2em, y: 5mm, width: 12mm, height: 12mm"), NULL},
    {SIZED, 0.098, 0.049, GROUP("x: 5mm, y: 5mm, width: 20mm, height: 20mm, fit: contain"),
     GROUP("x: 5mm, y: 5mm, width: 22.5mm, height: 21mm, fit: contain")},
    /* A picture as wide as a share of its column, 6in here, stays one, in whole percent and no
     * wider than its column. */
    {SIZED, 0.3, 0, PICTURE("x: 1in, y: 0.2in, width: 25%"),
     PICTURE("x: 1in, y: 0.2in, width: 30%")},
    {SIZED, -0.25, -0.25, PICTURE("x: 1in, y: 0.2in, width: 12.5%"),
     PICTURE("x: 1in, y: 0.2in, width: 8%")},
    {SIZED, 5, 0, PICTURE("x: 1in, y: 0.2in, width: 25%"),
     PICTURE("x: 1in, y: 0.2in, width: 100%")},
    {MOVED, 0.1, 0, PICTURE("x: 1in, y: 0.2in, width: 25%"),
     PICTURE("x: 1.1in, y: 0.2in, width: 25%")},
};

/* On a page alone: a length left out, in the unit of those its call has, with none in points; an
 * em, a problem there whose shape stands as with none, kept where it is not what moves; a frame;
 * and a line's end. */
static const row on_page[] = {
    {MOVED, 0.098, 0.098, GROUP("rotation: 10deg"), GROUP("x: 7pt, y: 7pt, rotation: 10deg")},
    {MOVED, 0.098, 0, GROUP("rotation: 10deg"), GROUP("x: 7pt, rotation: 10deg")},
    {MOVED, 0.098, 0, RECT("width: 12mm, height: 12mm"),
     RECT("x: 2.5mm, width: 12mm, height: 12mm")},
    {PRESSED, 0, KEY, RECT("x: 2em, y: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 2em, y: 5.5mm, width: 12mm, height: 12mm")},
    {MOVED, 0, 0.098, RECT("x: 5mm, width: 12mm, height: 12mm"),
     RECT("x: 5mm, y: 2.5mm, width: 12mm, height: 12mm")},
    {MOVED, 0, 0.098, GROUP("x: 5mm, rotation: 10deg"), GROUP("x: 5mm, y: 2.5mm, rotation: 10deg")},
    {MOVED, 0.098, 0, "\\frame(f, x: 30mm, y: 5mm, width: 40mm, height: 40mm)",
     "\\frame(f, x: 32.5mm, y: 5mm, width: 40mm, height: 40mm)"},
    {PRESSED, KEY, 0, "\\frame(f, x: 1in, y: 1in, width: 2in, height: 2in)",
     "\\frame(f, x: 1.02in, y: 1in, width: 2in, height: 2in)"},
    {SIZED, 0.098, 0.098, "\\frame(f, x: 30mm, y: 5mm, width: 40mm, height: 2in)",
     "\\frame(f, x: 30mm, y: 5mm, width: 42.5mm, height: 2.1in)"},
    {SIZED, 0.098, 0, "\\line(x: 30mm, y: 5mm, to: (x: 40mm, y: 10mm), stroke: black)",
     "\\line(x: 30mm, y: 5mm, to: (x: 42.5mm, y: 10mm), stroke: black)"},
};

static int64_t steps_of(double inches)
{
    const double steps = inches * (double)LITRYN_LIVE_STEPS;
    return (int64_t)(steps < 0 ? steps - 0.5 : steps + 0.5);
}

static litryn_quantity_length length_of(int64_t steps)
{
    return litryn_live_steps((litryn_u64)(steps < 0 ? -steps : steps), steps < 0);
}

/* `free` an object of a paginate's text, on its one line, else one of a page, whose story
 * `\\frame(f)` shows. */
static bool document_of(const char *call, bool free, char *out, size_t size)
{
    const char *options = strchr(call, '(') + 1;
    options = *options == '"' ? strchr(options, ' ') + 1 : options; /* After a picture's file. */
    const int name = (int)(options - call);
    const int n =
        free ? snprintf(out, size,
                        "\\paginate(text, width: 8in, height: 4in, margin: 1in){%.*sanchor: free, "
                        "%sWords.}\n",
                        name, call, options)
             : snprintf(out, size, "\\page(p, width: 8in, height: 9in){\n  %s\n}\n%s", call,
                        strstr(call, "\\frame") ? "\\story(s, through: f){Words.}\n" : "");
    CHECK(n > 0 && (size_t)n < size);
    return true;
}

static litryn_quantity_length grown(litryn_quantity_length at, int64_t steps)
{
    const litryn_quantity by = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = length_of(steps)};
    const litryn_quantity from = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = at};
    litryn_quantity_outcome outcome;
    litryn_quantity sum = from;
    (void)litryn_quantity_binary(from, by, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum);
    return sum.as.length;
}

/* The gesture as the canvas sends it, `back` the other way; *committed, whether it wrote. */
static bool gesture_sent(litryn_editor_session *session, const row *g, bool free, bool back,
                         litryn_u64 *sequence, bool *committed)
{
    const int64_t across = back ? -steps_of(g->across) : steps_of(g->across);
    const int64_t down = back ? -steps_of(g->down) : steps_of(g->down);
    const litryn_u64 revision = litryn_editor_session_state(session).revision;
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = revision,
                               .given = g->gesture == PRESSED ? LITRYN_FORM_NUDGED
                                                              : LITRYN_FORM_DRAGGED};
    litryn_editor_receipt receipt;
    if (free)
    {
        unsigned char text[16 + 4];
        const uint64_t words[2] = {(uint64_t)across, (uint64_t)down};
        for (size_t k = 0; k < 16; ++k)
        {
            text[k] = (unsigned char)(words[k / 8] >> (56 - 8 * (k % 8)));
        }
        memcpy(text + 16, "text", 4);
        c.kind = LITRYN_EDITOR_FREE_MOVE;
        c.to = g->gesture == SIZED ? 10 : 0;
        c.text = text;
        c.length = sizeof(text);
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
        *committed = receipt.update.committed;
        return receipt.status == LITRYN_OK;
    }
    litryn_publishing_report report;
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(session, revision, &report) == LITRYN_OK &&
          report.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(report.result, &view) == LITRYN_OK && view.node_count);
    const bool frame = view.nodes[0].kind == LITRYN_PUBLISHING_NODE_FRAME;
    const char *const id = frame ? "f" : "#0";
    litryn_publishing_tree_request moved = {.action = LITRYN_PUBLISHING_TREE_TRANSLATE,
                                            .ids = &id,
                                            .count = 1,
                                            .dx = length_of(across),
                                            .dy = length_of(down)};
    litryn_publishing_graphic shape = {0};
    if (g->gesture != SIZED)
    {
        c.kind = LITRYN_EDITOR_PAGE_TREE;
        c.tree = &moved;
    }
    else if (frame)
    {
        const litryn_quantity_length *const lengths =
            litryn_publishing_frame_at(view.order, 0).definition->lengths;
        c.kind = LITRYN_EDITOR_FRAME_GEOMETRY;
        c.text = id;
        c.length = 1;
        c.frame_fields = 1u << LITRYN_PUBLISHING_WIDTH | 1u << LITRYN_PUBLISHING_HEIGHT;
        c.frame_lengths[LITRYN_PUBLISHING_WIDTH] = grown(lengths[LITRYN_PUBLISHING_WIDTH], across);
        c.frame_lengths[LITRYN_PUBLISHING_HEIGHT] = grown(lengths[LITRYN_PUBLISHING_HEIGHT], down);
    }
    else
    {
        shape = view.graphics[0];
        shape.id = id;
        shape.page_id = "p";
        shape.lengths[2] = grown(shape.lengths[2], across);
        shape.lengths[3] = grown(shape.lengths[3], down);
        c.kind = LITRYN_EDITOR_GRAPHIC;
        c.graphic = &shape;
        c.graphic_operation = LITRYN_PUBLISHING_GRAPHIC_UPDATE;
    }
    const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
    litryn_publishing_report_destroy(&report);
    CHECK(r == LITRYN_OK);
    *committed = receipt.update.committed;
    return receipt.status == LITRYN_OK;
}

static bool undone(litryn_editor_session *session, litryn_u64 *sequence)
{
    const litryn_editor_command c = {.sequence = (*sequence)++,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_UNDO};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    return true;
}

static bool row_written(const row *g, bool free)
{
    char source[512];
    char expected[512];
    CHECK(document_of(g->call, free, source, sizeof(source)) &&
          document_of(g->expected ? g->expected : g->call, free, expected, sizeof(expected)));
    const bool wrote = strcmp(source, expected) != 0;
    test_allocator_state memory = {0};
    litryn_editor_session *session;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 87, &policy, source,
                                                  strlen(source), NULL, 0, NULL,
                                                  &session) == LITRYN_OK &&
          litryn_editor_session_library_supply(session, "images/dot.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK &&
          ready(session));
    litryn_u64 sequence = 1;
    bool committed = false;
    const bool sent = gesture_sent(session, g, free, false, &sequence, &committed);
    if (sent == !g->expected)
    {
        fprintf(stderr, "%s %s: %s\n", sent ? "took" : "refused", free ? "in text" : "on a page",
                g->call);
    }
    CHECK(sent == !!g->expected && bytes_are(session, expected) && committed == wrote &&
          litryn_editor_session_history(session).steps == wrote);
    litryn_live_report report;
    const litryn_live_file picture = {.path = "images/dot.png",
                                      .path_length = strlen("images/dot.png"),
                                      .bytes = test_png_bytes,
                                      .length = sizeof(test_png_bytes)};
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          equals_cold_with_file(session, &report, &policy, &picture));
    if (wrote && g->gesture == PRESSED)
    {
        CHECK(gesture_sent(session, g, free, true, &sequence, &committed) && committed &&
              bytes_are(session, source));
        CHECK(undone(session, &sequence) && bytes_are(session, expected));
    }
    CHECK(!wrote || (undone(session, &sequence) && bytes_are(session, source)));
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count);
    return true;
}

static bool rows_written(const row *rows, size_t count, bool free)
{
    bool passed = true;
    for (size_t i = 0; i < count; ++i)
    {
        passed = row_written(&rows[i], free) && passed;
    }
    return passed;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    const size_t both = sizeof(everywhere) / sizeof(everywhere[0]);
    bool passed = rows_written(everywhere, both, true);
    passed = rows_written(everywhere, both, false) && passed;
    passed = rows_written(in_text, sizeof(in_text) / sizeof(in_text[0]), true) && passed;
    passed = rows_written(on_page, sizeof(on_page) / sizeof(on_page[0]), false) && passed;
    litryn_font_opentype_destroy(session_native.fonts);
    passed = passed && !fonts.live_count;
    printf("%s lengths a gesture writes: its call's unit, whole steps, no other length\n",
           passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}
