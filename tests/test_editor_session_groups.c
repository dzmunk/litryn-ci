/* Prose written as a literal group takes every command the same text in braces takes (EDITING
 * "Prose in a literal group"): each command over a selection of both leaves one document, once the
 * groups it left closed are opened, and goes on from there alike. */
#include "edit_general.h"
#include "live_session_internal.h"
#include "source_edits.h"
#include "test_editor_session.h"
#include "test_marked_text.h"
#include "test_session_families.h"

/* The bytes of a session's source with every literal group of its prose opened. */
static bool opened_bytes(litryn_editor_session *session, litryn_vector *out)
{
    const litryn_live_session *const s = session->live;
    const litryn_u64 revision = litryn_source_revision(s->source);
    litryn_vector places, edits;
    CHECK(litryn_vector_init(&places, litryn_allocator_system(), sizeof(size_t),
                             _Alignof(size_t)) == LITRYN_OK &&
          litryn_vector_init(&edits, litryn_allocator_system(), sizeof(litryn_source_edit),
                             _Alignof(litryn_source_edit)) == LITRYN_OK &&
          litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    for (size_t i = 0; i < litryn_syntax_tree_node_count(s->syntax); ++i)
    {
        litryn_syntax_node_info node;
        CHECK(litryn_syntax_tree_node(s->syntax, i, &node) == LITRYN_OK);
        const size_t at = node.start + node.length / 2;
        CHECK(node.kind != LITRYN_SYNTAX_LITERAL ||
              litryn_vector_append(&places, &at, 1) == LITRYN_OK);
    }
    CHECK(litryn_general_edit_groups_open(s->source, revision, s->syntax, places.data,
                                          places.length, &edits) == LITRYN_OK);
    const litryn_source_edit *const e = edits.data;
    size_t at = 0;
    for (size_t i = 0; i <= edits.length; ++i)
    {
        const size_t until = i < edits.length ? e[i].start : litryn_source_length(s->source);
        CHECK(litryn_vector_reserve(out, out->length + (until - at)) == LITRYN_OK);
        CHECK(until == at ||
              litryn_source_copy(s->source, revision, at, until - at,
                                 (unsigned char *)out->data + out->length) == LITRYN_OK);
        out->length += until - at;
        if (i < edits.length)
        {
            CHECK(litryn_vector_append(out, e[i].insert, e[i].insert_length) == LITRYN_OK);
            at = until + e[i].delete_length;
        }
    }
    litryn_vector_destroy(&edits);
    litryn_vector_destroy(&places);
    return true;
}

/* What is done at a selection, or at a caret: a caret has no words to format. */
typedef struct given
{
    const char *name;
    litryn_editor_command command;
    bool words;
} given;

#define EDIT(act, bytes) \
    {.kind = LITRYN_EDITOR_VISUAL_EDIT, \
     .action = LITRYN_LIVE_EDIT_##act, \
     .text = (bytes), \
     .length = sizeof(bytes) - 1}
#define MARK(mark, turned) \
    {.kind = LITRYN_EDITOR_SET_FORMAT, \
     .format_visual = true, \
     .wrapper = LITRYN_AUTHORED_WRAPPER_##mark, \
     .wrapper_state = LITRYN_AUTHORED_EDIT_WRAPPER_##turned}
#define KIND(named, at) \
    {.kind = LITRYN_EDITOR_PARAGRAPH_KIND, \
     .format_visual = true, \
     .paragraph_kind = LITRYN_LIVE_KIND_##named, \
     .level = (at)}
static const given givens[] = {
    {"a letter", EDIT(REPLACE_RANGE, "x"), false},
    {"a space", EDIT(REPLACE_RANGE, " "), false},
    {"a brace", EDIT(REPLACE_RANGE, "{"), false},
    {"a hyphen", EDIT(REPLACE_RANGE, "-"), false},
    {"lines", EDIT(REPLACE_RANGE, "p\\q\nr s"), false},
    {"Enter", EDIT(PARAGRAPH_BREAK, ""), false},
    {"Backspace", EDIT(DELETE_BACKWARD, ""), false},
    {"Delete", EDIT(DELETE_FORWARD, ""), false},
    {"a cut", EDIT(REPLACE_RANGE, ""), true},
    {"Strong", MARK(STRONG, ON), true},
    {"Strong off", MARK(STRONG, OFF), true},
    {"Emphasis", MARK(EMPHASIS, ON), true},
    {"Emphasis off", MARK(EMPHASIS, OFF), true},
    {"Underline", MARK(UNDERLINE, ON), true},
    {"Superscript", MARK(SUPERSCRIPT, ON), true},
    {"a style", {.kind = LITRYN_EDITOR_TEXT_STYLE, .format_visual = true, .style = "big"}, true},
    {"a paragraph style",
     {.kind = LITRYN_EDITOR_PARAGRAPH_STYLE, .format_visual = true, .style = "heavy"},
     false},
    {"alignment",
     {.kind = LITRYN_EDITOR_PARAGRAPH_COMPOSITION,
      .format_visual = true,
      .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
      .composition_amount = 2},
     false},
    {"a heading", KIND(HEADING, 2), false},
    {"a list", KIND(LIST, 0), false},
    {"a quote", KIND(QUOTE, 0), false},
};
#undef EDIT
#undef MARK
#undef KIND

/* The same places of two sessions that show the same: 0 the text with groups, 1 its twin. */
typedef struct twins
{
    document of[2];
    litryn_live_edit_target at[2];
    bool blocks; /* What the pages show is compared where the source differs in form. */
} twins;

static bool stops_alike(twins *t, size_t *count)
{
    size_t counts[2];
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_snapshot snap;
        litryn_native_edit_view view;
        CHECK(ready(t->of[i].session) &&
              litryn_editor_session_snapshot(t->of[i].session, &snap) == LITRYN_OK &&
              snap.interaction && litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK);
        counts[i] = 2 * view.count;
    }
    *count = counts[0];
    return counts[0] == counts[1];
}

static bool told(twins *t, const char *what, const given *g)
{
    fprintf(stderr, "  %s: %s\n", what, g->name);
    text_told(&t->of[0], "group");
    text_told(&t->of[1], "twin ");
    return false;
}

/* A target's two ends as the page shows them: a place between two letters is a stop of either. */
static bool ends_of(twins *t, size_t i, litryn_native_edit_stop out[2])
{
    litryn_live_snapshot snap;
    litryn_native_edit_view view;
    CHECK(litryn_editor_session_snapshot(t->of[i].session, &snap) == LITRYN_OK &&
          snap.interaction && litryn_native_edit_get(snap.interaction, &view) == LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, view.identity, t->at[i].anchor, &out[0]) ==
              LITRYN_OK &&
          litryn_native_edit_stop_get(snap.interaction, view.identity, t->at[i].focus, &out[1]) ==
              LITRYN_OK);
    return true;
}

static bool places_alike(twins *t)
{
    litryn_native_edit_stop ends[2][2];
    CHECK(ends_of(t, 0, ends[0]) && ends_of(t, 1, ends[1]));
    bool alike = true;
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_native_edit_stop *const a = &ends[0][k], *const b = &ends[1][k];
        alike = alike && a->logical == b->logical && a->page == b->page && a->line == b->line &&
                a->x == b->x;
    }
    return alike;
}

/* Whether the pages of both are the same, text and tags. */
static bool shown_alike(twins *t)
{
    litryn_vector pages[2];
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(t->of[i].session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK &&
              litryn_editor_session_proof(t->of[i].session, report.revision, report.publication,
                                          true, SIZE_MAX, 64 * 1024 * 1024, false,
                                          &pages[i]) == LITRYN_OK);
    }
    const bool same = pages[0].length == pages[1].length &&
                      !memcmp(pages[0].data, pages[1].data, pages[0].length);
    litryn_vector_destroy(&pages[0]);
    litryn_vector_destroy(&pages[1]);
    return same;
}

/* The command given to both, and what it leaves compared: whether it was taken, the source with
 * the groups opened, and the page's caret or selection, `left` whether there is one. */
static bool given_alike(twins *t, const given *g, bool *left)
{
    litryn_editor_receipt receipt[2];
    bool found[2] = {false, false};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_editor_command c = g->command;
        c.target = t->at[i];
        CHECK(execute(&t->of[i], c, &receipt[i]));
    }
    if (receipt[0].status != receipt[1].status ||
        receipt[0].update.committed != receipt[1].update.committed ||
        receipt[0].format.reason != receipt[1].format.reason)
    {
        fprintf(stderr, "status %d and %d, reason %d and %d\n", (int)receipt[0].status,
                (int)receipt[1].status, (int)receipt[0].format.reason,
                (int)receipt[1].format.reason);
        return told(t, "not taken alike", g);
    }
    litryn_vector bytes[2];
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(opened_bytes(t->of[i].session, &bytes[i]));
    }
    const bool same = bytes[0].length == bytes[1].length &&
                      !memcmp(bytes[0].data, bytes[1].data, bytes[0].length);
    litryn_vector_destroy(&bytes[0]);
    litryn_vector_destroy(&bytes[1]);
    if (!same && !(t->blocks && shown_alike(t)))
    {
        return told(t, "not one document", g);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        found[i] = settled_selection(t->of[i].session, &t->at[i]);
    }
    *left = found[0];
    const bool alike = found[0] == found[1] && (!found[0] || places_alike(t));
    if (!alike)
    {
        fprintf(stderr, "left %d and %d, from %zu to %zu and from %zu to %zu\n", found[0], found[1],
                t->at[0].anchor, t->at[0].focus, t->at[1].anchor, t->at[1].focus);
    }
    return alike || told(t, "not one selection", g);
}

/* One command from one stop to another in both, a letter typed where it left the caret, and the
 * history back to what was written. */
static bool command_alike(const marked_text text[2], bool blocks, const given *g, size_t anchor,
                          size_t focus)
{
    twins t = {.blocks = blocks};
    native_selection p;
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(document_open(&t.of[i], &text[i]) && ready(t.of[i].session) &&
              target_of(t.of[i].session, anchor, focus, &t.at[i]));
    }
    CHECK(litryn_live_selection_get(t.of[0].session->live, t.at[0], &p) == LITRYN_OK);
    t.of[0].from = p.source.start;
    t.of[0].to = p.source.start + p.source.length;
    bool left = false;
    bool alike = given_alike(&t, g, &left) && (!left || given_alike(&t, &givens[0], &left));
    for (size_t i = 0; alike && i < 2; ++i)
    {
        while (litryn_editor_session_history(t.of[i].session).cursor)
        {
            CHECK(step(&t.of[i], LITRYN_EDITOR_UNDO));
        }
        alike = holds_text(&t.of[i], &text[i], false) || told(&t, "not undone", g);
    }
    CHECK(document_close(&t.of[0]) && document_close(&t.of[1]));
    if (!alike)
    {
        CHECK(document_open(&t.of[0], &text[0]));
        t.of[0].from = p.source.start;
        t.of[0].to = p.source.start + p.source.length;
        text_told(&t.of[0], anchor > focus ? "given backwards in" : "given in");
        CHECK(document_close(&t.of[0]));
    }
    return alike;
}

/* The first of the page's stops that is the text's own: those before are the other text's. */
static bool own_stops(document *d, size_t stops, size_t *first)
{
    litryn_live_edit_target at;
    native_selection p = {0};
    for (*first = 0; *first < stops; ++*first)
    {
        CHECK(target_of(d->session, *first, *first, &at) &&
              litryn_live_selection_get(d->session->live, at, &p) == LITRYN_OK);
        if (p.source.start >= sizeof(declared) - 1)
        {
            return true;
        }
    }
    return false;
}

/* The next two stops from `first` on that a selection is made between, which stand in one text. */
static bool ends_chosen(document *d, size_t first, size_t stops, unsigned long long *seed,
                        size_t ends[2])
{
    litryn_live_snapshot snap;
    CHECK(litryn_editor_session_snapshot(d->session, &snap) == LITRYN_OK && snap.interaction);
    do
    {
        for (size_t i = 0; i < 2; ++i)
        {
            *seed = *seed * 6364136223846793005ull + 1442695040888963407ull;
            ends[i] = first + (size_t)(*seed >> 33) % (stops - first);
        }
    } while (!litryn_native_edit_same_text(snap.interaction, ends[0], ends[1]));
    return true;
}

/* Every command at every caret of a text, and over `ranges` selections of it. */
static bool text_alike(const char *line, bool blocks, size_t ranges)
{
    marked_text text[2];
    twins t = {.blocks = blocks};
    litryn_vector bytes;
    size_t stops = 0;
    size_t first = 0;
    CHECK(marked_read(line, strlen(line), &text[0]) && document_open(&t.of[0], &text[0]) &&
          ready(t.of[0].session) && opened_bytes(t.of[0].session, &bytes));
    const size_t head = sizeof(declared) - 1;
    text[1] = (marked_text){.length = bytes.length - head - (sizeof(closed) - 1)};
    CHECK(text[1].length < sizeof(text[1].bytes));
    memcpy(text[1].bytes, (const char *)bytes.data + head, text[1].length);
    litryn_vector_destroy(&bytes);
    CHECK(document_open(&t.of[1], &text[1]));
    bool passed = stops_alike(&t, &stops) && own_stops(&t.of[0], stops, &first);
    if (!passed)
    {
        text_told(&t.of[0], "group");
        text_told(&t.of[1], "twin ");
    }
    CHECK(document_close(&t.of[1]) && passed && stops);
    unsigned long long seed = 1469598103934665603ull;
    for (size_t k = first; k < stops + ranges; ++k)
    {
        size_t ends[2] = {k, k};
        CHECK(k < stops || ends_chosen(&t.of[0], first, stops, &seed, ends));
        for (size_t i = 0; i < COUNT(givens); ++i)
        {
            if (ends[0] != ends[1] || !givens[i].words)
            {
                passed = command_alike(text, blocks, &givens[i], ends[0], ends[1]) && passed;
            }
        }
    }
    return document_close(&t.of[0]) && passed;
}

static bool groups_alike(void)
{
    static const char *const texts[] = {
        "‹›a \\strong[[ kone ktwo {k} ]] b",
        "‹›\\format(font-size: 14pt)[=[a\\b]]c]=]\\emph[[d]]",
        "‹›\\emph[[b⏎⏎{c⏎⏎{]]",
    };
    bool passed = true;
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        passed = text_alike(texts[i], false, 24) && passed;
    }
    /* At each caret of the text a declared command is given. */
    passed = text_alike("‹›a \\marking[[kone {k}]] b", false, 0) && passed;
    CHECK(passed);
    puts("PASS prose in a literal group takes every command as the same text in braces does");
    return true;
}

static bool blocks_alike(void)
{
    static const char *const texts[] = {
        "‹›\\heading[[-- a b]]¶\\block[[⏎c⏎d⏎]]¶e",
        "‹›\\list{⏎  \\item[[a b]]⏎  \\item[[c]]⏎}¶d",
        "‹›x\\footnote[[ a b ]] y",
        "‹›\\table{⏎  \\row{\\cell[[a|b]] | c}⏎}",
        "‹›\\quote[[a⏎⏎b]]¶\\strong{c \\emph[[d]]}",
    };
    bool passed = true;
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        passed = text_alike(texts[i], true, 12) && passed;
    }
    CHECK(passed);
    puts("PASS a block written as a literal group takes every command as one in braces does");
    return true;
}

/* What is typed in a note written as a literal group may take the group's delimiters only
 * together, and only to write braces for them. */
static bool delimiters_owned(void)
{
    static const char line[] = "‹›x\\footnote[[a b]] y";
    marked_text text;
    document d = {0};
    CHECK(marked_read(line, strlen(line), &text) && document_open(&d, &text) && ready(d.session));
    litryn_live_session *const s = d.session->live;
    const size_t open = sizeof(declared) - 1 + strlen("x\\footnote");
    const size_t body = open + 2;
    native_selection p = {0};
    size_t stop = 0;
    do
    {
        litryn_live_edit_target at;
        CHECK(target_of(d.session, stop, stop, &at) &&
              litryn_live_selection_get(s, at, &p) == LITRYN_OK);
    } while (p.source.start != body + 1 && ++stop < 1000);
    CHECK(p.source.start == body + 1);

    const struct
    {
        bool owned;
        size_t count;
        litryn_source_edit edits[3];
    } rows[] = {
        {true, 1, {{body + 1, 0, "X", 1}}},
        {true, 3, {{open, 2, "{", 1}, {body + 1, 0, "X", 1}, {body + 3, 2, "}", 1}}},
        {true, 2, {{open, 3, "{X", 2}, {body + 2, 3, "Y}", 2}}},
        {true, 1, {{open, 7, "{X}", 3}}},
        {false, 2, {{open, 2, "{", 1}, {body + 1, 0, "X", 1}}},
        {false, 2, {{body + 1, 0, "X", 1}, {body + 3, 2, "}", 1}}},
        {false, 2, {{open, 2, "[", 1}, {body + 3, 2, "}", 1}}},
        {false, 2, {{open, 2, "{", 1}, {body + 3, 2, "]", 1}}},
        {false, 2, {{open, 1, "{", 1}, {body + 3, 2, "}", 1}}},
        {false, 2, {{open, 2, "{", 1}, {body + 4, 1, "}", 1}}},
        {false, 2, {{open, 2, "{", 1}, {body + 3, 3, "}", 1}}},
        {false, 2, {{open - 1, 3, "{", 1}, {body + 3, 2, "}", 1}}},
        {false, 1, {{open, 7, "{", 1}}},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const litryn_result r = litryn_forward_typed_edits(
            &p.owner->edits, litryn_render_frame_semantics(p.owner->frame), s->source, s->syntax,
            document_authored(s), p.target, litryn_native_capture_default_limits().targets,
            rows[i].edits, rows[i].count);
        if (r != (rows[i].owned ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT))
        {
            fprintf(stderr, "delimiters, row %zu: %d\n", i, (int)r);
            return false;
        }
    }
    CHECK(document_close(&d));
    puts("PASS typing takes a literal group's delimiters only to write braces for both");
    return true;
}

/* Two valid forwarded inputs. A code target from the first cannot admit an edit of the second,
 * even if its authority table names the second and the proposed bytes fit there. */
static bool code_owned(void)
{
    static const char line[] = "\\marking{\\verb{a‹›b}} \\marking{\\verb{cd}}";
    marked_text text;
    document d = {0};
    CHECK(marked_read(line, strlen(line), &text) && document_open(&d, &text) && ready(d.session));
    litryn_live_session *const s = d.session->live;
    native_selection p = {0};
    size_t stop = 0;
    do
    {
        litryn_live_edit_target at;
        CHECK(target_of(d.session, stop, stop, &at) &&
              litryn_live_selection_get(s, at, &p) == LITRYN_OK);
    } while (p.source.start != d.from && ++stop < 1000);
    CHECK(p.source.start == d.from);
    litryn_forward_targets other = p.owner->edits;
    litryn_visual_authority authorities[3];
    CHECK(other.authorities.length == COUNT(authorities));
    memcpy(authorities, other.authorities.data, sizeof(authorities));
    const litryn_forward_target held = litryn_forward_target_at(&other, NULL, p.target);
    CHECK(held.forwarded && !held.scoped && held.authority == 0 &&
          authorities[0].kind == LITRYN_VISUAL_FORWARD_INPUT &&
          authorities[1].kind == LITRYN_VISUAL_FORWARD_INPUT &&
          authorities[2].kind == LITRYN_VISUAL_DIRECT_STORY &&
          authorities[0].scope.forward != authorities[1].scope.forward);
    const litryn_evaluated_view *view = litryn_render_frame_semantics(p.owner->frame);
    const litryn_forward_limits limits = litryn_native_capture_default_limits().targets;
    const litryn_source_edit first = {d.from, 0, "X", 1};
    const litryn_source_edit second = {d.from + strlen("b}} \\marking{\\verb{c"), 0, "X", 1};
    CHECK(litryn_forward_typed_edits(&other, view, s->source, s->syntax, document_authored(s),
                                     p.target, limits, &first, 1) == LITRYN_OK);
    CHECK(litryn_forward_typed_edits(&other, view, s->source, s->syntax, document_authored(s),
                                     p.target, limits, &second,
                                     1) == LITRYN_ERROR_INVALID_ARGUMENT);
    other.authorities.data = authorities;
    authorities[0] = authorities[1];
    CHECK(litryn_forward_typed_edits(&other, view, s->source, s->syntax, document_authored(s),
                                     p.target, limits, &second,
                                     1) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Even the enclosing story has no direct path through the declared command. */
    authorities[0] = authorities[2];
    CHECK(litryn_forward_typed_edits(&other, view, s->source, s->syntax, document_authored(s),
                                     p.target, limits, &first, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(document_close(&d));
    puts("PASS a forwarded code target admits only edits in its own input");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(groups_alike());
    SESSION_CASE(blocks_alike());
    SESSION_CASE(delimiters_owned());
    SESSION_CASE(code_owned());
    return passed;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
    {
        return 1;
    }
    litryn_font_resource *const faces = session_families_open(session_usual_families, 2);
    CHECK(faces);
    session_native = worker_policy(false);
    const int result = run_case_lists(argc, argv, session_cases, NULL, &fonts);
    session_families_close(faces);
    return result;
}
