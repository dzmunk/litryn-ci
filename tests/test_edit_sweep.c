/* Every boundary between two texts of every given document, edited as a person edits it
 * (EDITING "The general edit"): a selection from inside the earlier text into the later one,
 * deleted, typed over and replaced by Enter, and Backspace at the later text's first stop. Each
 * edit either commits or is refused for a reason that is not a missing edit; a committed edit's
 * bytes hold no more problems than the bytes before it (an independent full lex, parse and
 * lowering) and evaluate as they did, and Undo gives the bytes back exactly, laid out again as
 * they were when opened; a document not laid out when opened fails. A paragraph's whole text is
 * deleted too, and Backspace pressed where it stood. Every key at a paragraph's start, middle and
 * end, and Enter and typing over its text, commits, does nothing or is refused by name; so is Enter
 * on the line an emptied paragraph leaves. A long document is sampled, and the line it prints says
 * so; --edges 0, --firsts 0 and --keys 0 try every boundary and every paragraph. --share K/M takes
 * every M-th of what the given documents' sweeps try, from the K-th on: the M shares take as long
 * as each other and together try everything once.
 * --table prints every refusal by its reason and the structure its selection crosses, the worklist
 * of the general edit; --verbose each refusal with the source around it. */
#include "native_pointer.h"
#include "test_editor_session.h"

#include <ctype.h>

#include "litryn/authored.h"
#include "litryn/syntax.h"

enum
{
    SWEEP_EDGES = 48, /* Boundaries tried in one document, spread evenly through it. */
    SWEEP_ROWS = 256,
    SWEEP_FIRSTS = 48, /* Paragraphs emptied, their first stop taking Backspace, likewise. */
    SWEEP_KEYS = 12,   /* Paragraphs whose keys are all tried, likewise. */
    SWEEP_ACTIONS = 5,
    SWEEP_BOUNDARY_ACTIONS = 4, /* Those tried at a boundary between two texts. */
};

static const char *const action_names[SWEEP_ACTIONS] = {"Delete", "type", "Enter", "Backspace",
                                                        "Delete key"};

/* litryn_live_edit_refusal's names, in value order, then an unnamed refusal: the general
 * edit's check failing or a form it does not rewrite, which is a missing edit. */
enum
{
    SWEEP_INTERNAL = 5
};

static const char *const refusal_names[SWEEP_INTERNAL + 1] = {
    "none", "cell-boundary", "profile", "source", "caption", "internal"};

typedef struct sweep_row
{
    unsigned refusal, action;
    char pair[96];
    size_t count;
    char example[64];
} sweep_row;

static sweep_row rows[SWEEP_ROWS];
static size_t row_count;
static size_t tried, committed, refused_count, failures, first_tried, emptied;
/* Whether the document being swept was laid out when it was opened. */
static bool opened_laid_out;
static size_t keys_tried, keys_refused, keys_idle, keys_unnamed;
static bool verbose; /* --verbose: each refusal with the source around its selection. */
static size_t share = 1, shares = 1, dealt; /* --share K/M, and what was dealt out so far. */

/* Whether the next boundary or paragraph of the sweep is this share's. */
static bool deal(void)
{
    return dealt++ % shares == share - 1;
}

/* The problems of `bytes` lexed, parsed and lowered on their own: syntax diagnostics and lowering
 * issues, as a cold Open counts them. */
static bool problems_of(const unsigned char *bytes, size_t length, size_t *out)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    bool ok =
        litryn_source_create(a, bytes, length, &source) == LITRYN_OK &&
        litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
        litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
        litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK &&
        litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source)) ==
            LITRYN_OK &&
        litryn_authored_lower_full(a, source, syntax, (litryn_source_id){11103}, &authored) ==
            LITRYN_OK;
    size_t count = ok ? litryn_syntax_tree_diagnostic_count(syntax) : 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         ok && litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        ok = litryn_authored_result_node(authored, h, &info) == LITRYN_OK;
        count += ok ? info.issue_count : 0;
    }
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    *out = count;
    return ok;
}

/* The innermost command name holding `at` below the one holding both ends, as the browser model
 * check names them: `paragraph` for text directly in it. */
static void structure_pair(const unsigned char *s, size_t length, size_t from, size_t to, char *out,
                           size_t size)
{
    /* A light scan: each `\name(...){` opens a span, `{` an anonymous one, `}` closes. */
    enum
    {
        DEPTH = 64
    };

    typedef struct
    {
        size_t start, name, name_length;
    } span;

    span stack[DEPTH], at[2][DEPTH];
    size_t depth = 0, depths[2] = {0, 0};
    bool taken[2] = {false, false};
    const size_t ends[2] = {from, to};
    for (size_t i = 0; i <= length; ++i)
    {
        for (int e = 0; e < 2; ++e)
        {
            if (!taken[e] && i >= ends[e])
            {
                memcpy(at[e], stack, sizeof(stack[0]) * depth);
                depths[e] = depth;
                taken[e] = true;
            }
        }
        if (i == length)
        {
            break;
        }
        if (s[i] == '-' && i + 1 < length && s[i + 1] == '-')
        {
            size_t k = i;
            while (k && (s[k - 1] == ' ' || s[k - 1] == '\t'))
            {
                --k;
            }
            if (!k || s[k - 1] == '\n')
            {
                while (i < length && s[i] != '\n')
                {
                    ++i;
                }
                continue;
            }
        }
        if (s[i] == '\\')
        {
            size_t k = i + 1;
            while (k < length &&
                   ((s[k] | 32) >= 'a' && (s[k] | 32) <= 'z'
                        ? true
                        : (k > i + 1 && ((s[k] >= '0' && s[k] <= '9') || s[k] == '-'))))
            {
                ++k;
            }
            if (k == i + 1)
            {
                ++i;
                continue;
            }
            const size_t name = i + 1, name_length = k - i - 1;
            if (k < length && s[k] == '(')
            {
                int nest = 0;
                do
                {
                    nest += s[k] == '(' ? 1 : s[k] == ')' ? -1 : 0;
                    ++k;
                } while (k < length && nest > 0);
            }
            if (k < length && s[k] == '{' && depth < DEPTH)
            {
                stack[depth++] = (span){k, name, name_length};
                i = k;
            }
            else
            {
                i = k - 1;
            }
        }
        else if (s[i] == '{' && depth < DEPTH)
        {
            stack[depth++] = (span){i, i, 0};
        }
        else if (s[i] == '}' && depth)
        {
            --depth;
        }
    }
    size_t k = 0;
    while (k < depths[0] && k < depths[1] && at[0][k].start == at[1][k].start)
    {
        ++k;
    }
    char names[2][40];
    for (int e = 0; e < 2; ++e)
    {
        if (k < depths[e])
        {
            const size_t n = at[e][k].name_length < 38 ? at[e][k].name_length : 38;
            names[e][0] = n ? '\\' : '{';
            memcpy(names[e] + 1, s + at[e][k].name, n);
            names[e][n + 1] = 0;
        }
        else
        {
            strcpy(names[e], "paragraph");
        }
    }
    snprintf(out, size, "%s -> %s", names[0], names[1]);
}

static void record(unsigned refusal, unsigned action, const char *pair, const char *example)
{
    for (size_t i = 0; i < row_count; ++i)
    {
        if (rows[i].refusal == refusal && rows[i].action == action && !strcmp(rows[i].pair, pair))
        {
            ++rows[i].count;
            return;
        }
    }
    if (row_count < SWEEP_ROWS)
    {
        sweep_row *r = &rows[row_count++];
        *r = (sweep_row){.refusal = refusal, .action = action, .count = 1};
        snprintf(r->pair, sizeof(r->pair), "%s", pair);
        snprintf(r->example, sizeof(r->example), "%s", example);
    }
}

/* The byte of the UTF-16 offset `units` in `s`. */
static size_t utf16_byte(const unsigned char *s, size_t length, size_t units)
{
    size_t i = 0, u = 0;
    while (i < length && u < units)
    {
        const unsigned char c = s[i];
        const size_t width = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        u += width == 4 ? 2 : 1;
        i += width;
    }
    return i < length ? i : length;
}

typedef struct sweep_stop
{
    size_t id, target;
} sweep_stop;

/* The id now of the stop `was` of an earlier publication of the same text, by where it stands: an
 * id is one publication's own. False when no stop stands there. */
static bool stop_now(litryn_editor_session *session, const litryn_native_edit_stop *was, size_t *id)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY &&
          litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    /* Most often the same one. */
    for (size_t i = 0; i <= geometry.count * 2; ++i)
    {
        const size_t at = i ? i - 1 : was->id;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, at, &stop) ==
                LITRYN_OK &&
            stop.logical == was->logical && stop.after == was->after && stop.page == was->page &&
            stop.x == was->x && stop.top == was->top && stop.bottom == was->bottom)
        {
            *id = at;
            return true;
        }
    }
    return false;
}

static bool snapshot_target(litryn_editor_session *session, size_t anchor, size_t focus,
                            litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, anchor, &stop) !=
            LITRYN_OK)
    {
        return false;
    }
    /* As the editor makes a selection: its focus stays in its anchor's text. */
    size_t scratch[64];
    size_t components[64];
    const litryn_native_pointer pointer = {.view = snap.inspection,
                                           .edit = snap.interaction,
                                           .identity = geometry.identity,
                                           .scratch = {scratch, 64},
                                           .components = components,
                                           .capacity = 64};
    litryn_native_edit_hit kept;
    if (litryn_native_pointer_focus(&pointer, anchor, focus, &kept) != LITRYN_OK ||
        kept.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        return false;
    }
    focus = kept.stop.id;
    *out = (litryn_live_edit_target){.epoch = snap.epoch,
                                     .generation = snap.generation,
                                     .revision = snap.revision,
                                     .attempt = snap.attempt,
                                     .publication = snap.publication,
                                     .evaluation = geometry.identity.evaluation,
                                     .resources = geometry.identity.resources,
                                     .target = stop.target,
                                     .anchor = anchor,
                                     .focus = focus};
    return true;
}

/* Whether the session's bytes evaluate and lay out: a document that did before an edit does after
 * it. The caller's failure names the phase it stops in. */
static bool evaluates(litryn_editor_session *session, litryn_live_phase *phase)
{
    litryn_live_report report;
    const bool ok = litryn_editor_session_prepare(session, &report) == LITRYN_OK;
    *phase = report.phase;
    return ok && report.phase == LITRYN_LIVE_READY;
}

/* One command, committed or not, at the session's revision. */
static bool sweep_command(litryn_editor_session *session, litryn_editor_command c,
                          litryn_u64 *sequence, bool *applied)
{
    c.sequence = (*sequence)++;
    c.revision = litryn_editor_session_state(session).revision;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    *applied = receipt.status == LITRYN_OK && receipt.update.committed;
    return true;
}

/* The control of `evaluates`: a document it takes, then the same with Lua that returns nothing,
 * which it must not. */
static bool evaluates_control(void)
{
    static const char text[] = "\\paginate(t, width: 4in, height: 6in, margin: 0.5in){\nOne.\n}\n";
    static const litryn_editor_source_change lua = {.text = "\\lua{return nil}\n",
                                                    .length = sizeof("\\lua{return nil}\n") - 1};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 4128, &policy, text,
                                                  sizeof(text) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    litryn_u64 sequence = 1;
    litryn_live_phase phase;
    bool applied;
    CHECK(evaluates(session, &phase));
    CHECK(sweep_command(session,
                        (litryn_editor_command){
                            .kind = LITRYN_EDITOR_SOURCE_EDIT, .changes = &lua, .count = 1},
                        &sequence, &applied) &&
          applied);
    CHECK(sweep_command(session, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &sequence,
                        &applied));
    CHECK(!evaluates(session, &phase) && phase == LITRYN_LIVE_EVALUATION);
    litryn_editor_session_destroy(session);
    return true;
}

/* Bytes Undo gave back that were laid out when they were opened are laid out again: an edit and
 * its Undo leave no text the layout refuses. */
static bool laid_out_again(const litryn_live_report *report, const char *example)
{
    if (opened_laid_out && (report->phase != LITRYN_LIVE_READY || report->status != LITRYN_OK))
    {
        fprintf(stderr, "FAIL %s: the bytes Undo gave back could not be laid out (%s)\n", example,
                litryn_result_string(report->status));
        ++failures;
        return false;
    }
    return true;
}

/* One edit at a boundary: its outcome recorded; committed, its bytes checked and undone. */
static bool sweep_edit(litryn_editor_session *session, const char *example, unsigned action,
                       size_t anchor, size_t focus, litryn_u64 *sequence)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    litryn_live_edit_target target;
    if (!laid_out_again(&report, example) || report.phase != LITRYN_LIVE_READY ||
        !snapshot_target(session, anchor, focus, &target))
    {
        return true; /* No stop there now: nothing to try. */
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    unsigned char *before = malloc(length + 1);
    CHECK(before);
    memcpy(before, bytes, length);
    size_t problems_before = 0;
    CHECK(problems_of(before, length, &problems_before));
    static const litryn_live_edit_action actions[SWEEP_BOUNDARY_ACTIONS] = {
        LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_LIVE_EDIT_REPLACE_RANGE,
        LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .typing = action == 1 ? *sequence : 0,
                               .target = target,
                               .action = actions[action],
                               .text = action == 1 ? "x" : NULL,
                               .length = action == 1 ? 1 : 0};
    litryn_editor_receipt receipt;
    const litryn_result r = litryn_editor_session_execute(session, &c, &receipt);
    ++tried;
    bool ok = true;
    if (r != LITRYN_OK)
    {
        fprintf(stderr, "FAIL %s: %s at stops %zu..%zu: %s\n", example, action_names[action],
                anchor, focus, litryn_result_string(r));
        ok = false;
    }
    else if (receipt.status == LITRYN_OK && receipt.update.committed)
    {
        ++committed;
        size_t after_length = 0;
        const unsigned char *after = litryn_editor_session_bytes(session, &after_length);
        size_t problems_after = 0;
        if (!problems_of(after, after_length, &problems_after) || problems_after > problems_before)
        {
            fprintf(stderr, "FAIL %s: %s at stops %zu..%zu wrote %zu problems, %zu before:\n%.*s\n",
                    example, action_names[action], anchor, focus, problems_after, problems_before,
                    (int)after_length, (const char *)after);
            ok = false;
        }
        litryn_live_phase phase;
        if (!evaluates(session, &phase))
        {
            after = litryn_editor_session_bytes(session, &after_length);
            fprintf(stderr,
                    "FAIL %s: %s at stops %zu..%zu wrote what does not evaluate (phase %d):\n"
                    "%.*s\n",
                    example, action_names[action], anchor, focus, (int)phase, (int)after_length,
                    (const char *)after);
            ok = false;
        }
        c = (litryn_editor_command){.sequence = (*sequence)++,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        after = litryn_editor_session_bytes(session, &after_length);
        if (after_length != length || memcmp(after, before, length))
        {
            fprintf(stderr, "FAIL %s: %s at stops %zu..%zu: Undo did not restore the bytes\n",
                    example, action_names[action], anchor, focus);
            ok = false;
        }
    }
    else if (receipt.status != LITRYN_OK)
    {
        ++refused_count;
        char pair[96] = "no range";
        if (receipt.has_selection)
        {
            structure_pair(before, length, utf16_byte(before, length, receipt.selection_from),
                           utf16_byte(before, length, receipt.selection_to), pair, sizeof(pair));
        }
        const unsigned refusal = receipt.has_selection && receipt.edit_refusal < SWEEP_INTERNAL
                                     ? receipt.edit_refusal
                                     : SWEEP_INTERNAL;
        record(refusal, action, pair, example);
        if (verbose && !receipt.has_selection)
        {
            printf("REFUSED %s %s internal: %s at stops %zu..%zu\n", example, action_names[action],
                   litryn_result_string(receipt.status), anchor, focus);
        }
        if (verbose && receipt.has_selection)
        {
            const size_t f = utf16_byte(before, length, receipt.selection_from);
            const size_t t = utf16_byte(before, length, receipt.selection_to);
            const size_t w = f > 60 ? f - 60 : 0;
            const size_t e = t + 60 < length ? t + 60 : length;
            printf("REFUSED %s %s %s: ", example, action_names[action], refusal_names[refusal]);
            for (size_t i = w; i < e; ++i)
            {
                fputs(i == f ? "[[" : "", stdout);
                fputs(i == t ? "]]" : "", stdout);
                if (before[i] == '\n')
                    fputs("\\n", stdout);
                else
                    putchar(before[i]);
            }
            putchar('\n');
        }
        if (receipt.status != LITRYN_ERROR_INVALID_ARGUMENT && receipt.status != LITRYN_ERROR_LIMIT)
        {
            fprintf(stderr, "FAIL %s: %s at stops %zu..%zu: %s\n", example, action_names[action],
                    anchor, focus, litryn_result_string(receipt.status));
            ok = false;
        }
    }
    failures += !ok;
    free(before);
    return true;
}

/* Whether STOP of the session's current geometry starts its paragraph's text, a character after
 * it, and its logical position; false when it is no stop of a text. */
static bool paragraph_start(litryn_editor_session *session, size_t id, bool *out, size_t *logical)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_stop stop;
    litryn_native_edit_hit start, end;
    *out = false;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_stop_get(snap.interaction, geometry.identity, id, &stop) != LITRYN_OK ||
        litryn_native_edit_unit_range(snap.interaction, geometry.identity, id,
                                      LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &start, &end) != LITRYN_OK)
    {
        return false;
    }
    /* A character starting its paragraph's text follows it, not an object (a note's mark, a
     * unit of its own), and nothing stands before it on its line (a field's text). */
    litryn_native_edit_cell cell;
    *out = start.outcome == LITRYN_NATIVE_EDIT_CARET && start.stop.target == stop.target &&
           start.stop.logical == stop.logical &&
           litryn_native_edit_read_cell(snap.interaction, id / 2, &cell) == LITRYN_OK &&
           cell.kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
           (cell.units & LITRYN_NATIVE_PARAGRAPH_BEFORE);
    for (size_t i = 0; *out && i < geometry.count; ++i)
    {
        litryn_native_edit_cell other;
        *out = i == id / 2 ||
               litryn_native_edit_read_cell(snap.interaction, i, &other) != LITRYN_OK ||
               other.kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER || other.suppressed ||
               other.page != cell.page || other.line != cell.line ||
               (cell.rtl ? other.left <= cell.left : other.right >= cell.right);
    }
    *logical = stop.logical;
    return true;
}

/* Whether the call at `s[at]` draws or holds a picture: a key never takes one away unless it
 * stands alone (an anchored object, Backspace after it). */
static bool picture_call(const unsigned char *s, size_t length, size_t at)
{
    static const char *const names[] = {"image",   "group", "rectangle", "ellipse", "line",
                                        "polygon", "path",  "figure",    "table",   "spread"};
    size_t end = at + 1;
    while (end < length && (isalnum(s[end]) || s[end] == '-'))
    {
        ++end;
    }
    for (size_t k = 0; k < sizeof(names) / sizeof(names[0]); ++k)
    {
        if (strlen(names[k]) == end - at - 1 && !memcmp(s + at + 1, names[k], end - at - 1))
        {
            return true;
        }
    }
    return false;
}

/* Counts, under syntax node `id` of `tree`, the bytes of the prose a person reads, byte by byte
 * into `counts` (its text runs, escapes' characters, literal groups' and `\\verbatim` bodies
 * and maths, not blank), and the calls drawing pictures into *pictures. Markup, names and values
 * are not text a person reads. */
static void prose_under(const litryn_syntax_tree *tree, const unsigned char *s, size_t length,
                        size_t id, size_t counts[256], size_t *pictures)
{
    size_t child = LITRYN_SYNTAX_NONE;
    if (litryn_syntax_tree_first_child(tree, id, &child) != LITRYN_OK)
    {
        return;
    }
    while (child != LITRYN_SYNTAX_NONE)
    {
        litryn_syntax_node_info info;
        if (litryn_syntax_tree_node(tree, child, &info) == LITRYN_OK)
        {
            const bool escape = info.kind == LITRYN_SYNTAX_PROSE_ESCAPE;
            if (escape || info.kind == LITRYN_SYNTAX_RAW_CONTENT ||
                info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD ||
                info.kind == LITRYN_SYNTAX_MATH_PAYLOAD)
            {
                for (size_t i = info.start + escape; i < info.start + info.length; ++i)
                {
                    counts[s[i]] += s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r';
                }
            }
            else
            {
                *pictures +=
                    info.kind == LITRYN_SYNTAX_CONSTRUCT && picture_call(s, length, info.start);
                prose_under(tree, s, length, child, counts, pictures);
            }
        }
        if (litryn_syntax_tree_next_sibling(tree, child, &child) != LITRYN_OK)
        {
            break;
        }
    }
}

/* The prose a person wrote in `bytes` and the pictures drawn (prose_under). */
static bool prose_of(const unsigned char *bytes, size_t length, size_t counts[256],
                     size_t *pictures)
{
    litryn_allocator a = litryn_allocator_system();
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    const bool ok =
        litryn_source_create(a, bytes, length, &source) == LITRYN_OK &&
        litryn_token_stream_create(a, &tokens) == LITRYN_OK &&
        litryn_syntax_tree_create(a, &syntax) == LITRYN_OK &&
        litryn_token_stream_lex(tokens, source, litryn_source_revision(source)) == LITRYN_OK &&
        litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source)) ==
            LITRYN_OK;
    memset(counts, 0, 256 * sizeof(*counts));
    *pictures = 0;
    if (ok)
    {
        prose_under(syntax, bytes, length, litryn_syntax_tree_root(syntax), counts, pictures);
    }
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return ok;
}

/* Whether `needle` stands in [from, to) of `s`. */
static bool holds(const unsigned char *s, size_t from, size_t to, const char *needle)
{
    const size_t n = strlen(needle);
    for (size_t i = from; i + n <= to; ++i)
    {
        if (!memcmp(s + i, needle, n))
        {
            return true;
        }
    }
    return false;
}

/* Backspace at a paragraph's first stop, as Word joins paragraphs: at the start of its story's
 * text (logical 0) nothing changes; elsewhere, committed, every character a person wrote stays,
 * and every picture but an anchored object standing alone, and the paragraph joins the one
 * before, so the caret stands inside a paragraph, not at one's start, unless an empty paragraph
 * before went (a `\blankline`), a break before it (a `\break`, as Word's page break), or the
 * paragraph was a list item whose bullet went (an `\item`). The key never takes an element away,
 * nor its kind, leaving its text a paragraph of its own. */
static bool sweep_first_stop(litryn_editor_session *session, const char *example, size_t id,
                             size_t logical, litryn_u64 *sequence)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    litryn_live_edit_target target;
    if (!laid_out_again(&report, example) || report.phase != LITRYN_LIVE_READY ||
        !snapshot_target(session, id, id, &target))
    {
        return true;
    }
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    unsigned char *before = malloc(length + 1);
    CHECK(before);
    memcpy(before, bytes, length);
    litryn_editor_command c = {.sequence = (*sequence)++,
                               .revision = litryn_editor_session_state(session).revision,
                               .kind = LITRYN_EDITOR_VISUAL_EDIT,
                               .target = target,
                               .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    ++first_tried;
    if (receipt.status == LITRYN_OK && receipt.update.committed)
    {
        size_t after_length = 0;
        const unsigned char *after = litryn_editor_session_bytes(session, &after_length);
        size_t head = 0, tail = 0;
        while (head < length && head < after_length && before[head] == after[head])
        {
            ++head;
        }
        while (tail < length - head && tail < after_length - head &&
               before[length - 1 - tail] == after[after_length - 1 - tail])
        {
            ++tail;
        }
        const size_t removed = length - head - tail, added = after_length - head - tail;
        /* The bytes removed, from the backslash a common prefix may end on. */
        const size_t from = head ? head - 1 : 0, to = head + removed;
        const bool kept = holds(before, from, to, "\\item") ||
                          holds(before, from, to, "\\blankline") ||
                          holds(before, from, to, "\\break");
        static size_t prose[3][256];
        size_t pictures[3] = {0, 0, 0};
        const bool read = prose_of(before, length, prose[0], &pictures[0]) &&
                          prose_of(after, after_length, prose[1], &pictures[1]) &&
                          prose_of(before + head, removed, prose[2], &pictures[2]);
        const bool text_kept = read && !memcmp(prose[0], prose[1], sizeof(prose[0]));
        /* Calls standing apart, holding no text, go whole (anchored objects). */
        size_t text_removed = 0;
        for (size_t b = 0; b < 256; ++b)
        {
            text_removed += prose[2][b];
        }
        const bool lone = !added && !text_removed;
        const bool pictures_kept = read && (pictures[1] == pictures[0] || lone);
        litryn_live_phase phase;
        if (!evaluates(session, &phase))
        {
            fprintf(stderr,
                    "FAIL %s: Backspace at a paragraph's first stop %zu wrote what does not "
                    "evaluate (phase %d)\n",
                    example, id, (int)phase);
            ++failures;
        }
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
        litryn_live_edit_target caret;
        size_t at = 0;
        bool starts = false;
        const bool moved = report.phase == LITRYN_LIVE_READY && relocated_caret(session, &caret) &&
                           paragraph_start(session, caret.anchor, &starts, &at);
        /* A caret placed at another story's start (logical 0) is the publication's relocation
         * not finding the edited story's stop: named, not judged here. */
        if (moved && starts && !at && !kept && !lone)
        {
            fprintf(stderr,
                    "NOTE %s: Backspace at a paragraph's first stop %zu (logical %zu) joined, and "
                    "the caret went to a story's start\n",
                    example, id, logical);
            starts = false;
        }
        if (!logical || !text_kept || !pictures_kept || (moved && starts && !kept && !lone))
        {
            fprintf(stderr,
                    "FAIL %s: Backspace at a paragraph's first stop %zu (logical %zu) %s: after "
                    "[%.*s], %zu bytes [%.*s] became %zu [%.*s]\n",
                    example, id, logical,
                    !logical         ? "changed its text's start"
                    : !text_kept     ? "took text away"
                    : !pictures_kept ? "took a picture away"
                                     : "left the caret at a paragraph's start",
                    (int)(head < 40 ? head : 40),
                    (const char *)before + head - (head < 40 ? head : 40), removed,
                    (int)(removed < 400 ? removed : 400), (const char *)before + head, added,
                    (int)(added < 400 ? added : 400), (const char *)after + head);
            ++failures;
        }
        c = (litryn_editor_command){.sequence = (*sequence)++,
                                    .revision = litryn_editor_session_state(session).revision,
                                    .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        after = litryn_editor_session_bytes(session, &after_length);
        CHECK(after_length == length && !memcmp(after, before, length));
    }
    free(before);
    return true;
}

/* One key at the caret `anchor`, or over the selection from it to `focus`, as the host sends it,
 * and Undo if it changed the text: refused, it names its reason and where. */
static bool sweep_key(litryn_editor_session *session, const char *example, unsigned action,
                      const litryn_native_edit_stop *from, const litryn_native_edit_stop *to,
                      litryn_u64 *sequence)
{
    size_t anchor = 0, focus = 0;
    CHECK(stop_now(session, from, &anchor) && stop_now(session, to, &focus));
    static const litryn_live_edit_action actions[SWEEP_ACTIONS] = {
        LITRYN_LIVE_EDIT_REPLACE_RANGE, LITRYN_LIVE_EDIT_REPLACE_RANGE,
        LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, LITRYN_LIVE_EDIT_DELETE_BACKWARD,
        LITRYN_LIVE_EDIT_DELETE_FORWARD};
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit hit;
    litryn_live_edit_target target;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY &&
          litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    if (action >= 3 && anchor == focus &&
        litryn_native_edit_adjacent(snap.interaction, geometry.identity, anchor, action == 4,
                                    &hit) == LITRYN_OK &&
        hit.outcome == LITRYN_NATIVE_EDIT_CARET)
    {
        focus = hit.stop.id;
    }
    if (!snapshot_target(session, anchor, focus, &target))
    {
        return true;
    }
    const litryn_editor_command c = {.sequence = (*sequence)++,
                                     .revision = litryn_editor_session_state(session).revision,
                                     .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                     .typing = action == 1 ? *sequence : 0,
                                     .target = target,
                                     .action = actions[action],
                                     .text = action == 1 ? "x" : NULL,
                                     .length = action == 1 ? 1 : 0};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &c, &receipt) == LITRYN_OK);
    ++keys_tried;
    if (receipt.status == LITRYN_OK)
    {
        bool undone = true;
        keys_idle += !receipt.update.committed;
        CHECK(!receipt.update.committed ||
              (sweep_command(session, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, sequence,
                             &undone) &&
               undone));
        return true;
    }
    ++keys_refused;
    if (!receipt.edit_refusal || !receipt.has_selection)
    {
        /* The paragraph it stands in. */
        char text[400];
        size_t shown = 0;
        litryn_native_edit_hit first, last;
        litryn_live_edit_target whole = target;
        if (litryn_editor_session_snapshot(session, &snap) == LITRYN_OK && snap.interaction &&
            litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
            litryn_native_edit_unit_range(snap.interaction, geometry.identity, anchor,
                                          LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &first,
                                          &last) == LITRYN_OK &&
            first.outcome == LITRYN_NATIVE_EDIT_CARET && last.outcome == LITRYN_NATIVE_EDIT_CARET)
        {
            (void)snapshot_target(session, first.stop.id, last.stop.id, &whole);
        }
        (void)litryn_editor_session_extract(session, whole, text, sizeof(text), &shown);
        fprintf(stderr, "UNNAMED %s: %s at stops %zu..%zu [%.*s]: %s\n", example,
                action_names[action], anchor, focus,
                (int)(shown < sizeof(text) ? shown : sizeof(text)), text,
                litryn_result_string(receipt.status));
        ++keys_unnamed;
    }
    return true;
}

/* All the text of the paragraph starting at stop `id` deleted, as its selection by triple click
 * is, then Backspace where it stood: each leaves what evaluates, the first a caret, and Undo
 * gives the bytes back. */
static bool sweep_emptied(litryn_editor_session *session, const char *example, size_t id,
                          litryn_u64 *sequence)
{
    litryn_live_report report;
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit first, last;
    litryn_live_edit_target target;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    if (report.phase != LITRYN_LIVE_READY ||
        litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK ||
        litryn_native_edit_unit_range(snap.interaction, geometry.identity, id,
                                      LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &first,
                                      &last) != LITRYN_OK ||
        first.outcome != LITRYN_NATIVE_EDIT_CARET || last.outcome != LITRYN_NATIVE_EDIT_CARET ||
        !snapshot_target(session, first.stop.id, last.stop.id, &target))
    {
        return true;
    }
    size_t length = 0, after_length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    unsigned char *before = malloc(length + 1);
    CHECK(before);
    memcpy(before, bytes, length);
    static const char *const names[2] = {"a paragraph's whole text deleted",
                                         "Backspace where a paragraph's text stood"};
    size_t undos = 0;
    for (int step = 0; step < 2; ++step)
    {
        bool applied;
        CHECK(sweep_command(session,
                            (litryn_editor_command){.kind = LITRYN_EDITOR_VISUAL_EDIT,
                                                    .target = target,
                                                    .action = LITRYN_LIVE_EDIT_DELETE_BACKWARD},
                            sequence, &applied));
        if (!applied)
        {
            break;
        }
        ++undos;
        emptied += !step;
        litryn_live_phase phase;
        const bool ok = evaluates(session, &phase);
        const bool caret = ok && relocated_caret(session, &target);
        if (!ok || !caret)
        {
            bytes = litryn_editor_session_bytes(session, &after_length);
            size_t head = 0;
            while (head < length && head < after_length && before[head] == bytes[head])
            {
                ++head;
            }
            const size_t from = head < 80 ? 0 : head - 80;
            fprintf(stderr, "FAIL %s: %s, stop %zu, %s (phase %d): [%.*s] became [%.*s]\n", example,
                    names[step], id, ok ? "left no caret" : "does not evaluate", (int)phase,
                    (int)(length - from < 240 ? length - from : 240), (const char *)before + from,
                    (int)(after_length - from < 240 ? after_length - from : 240),
                    (const char *)bytes + from);
            ++failures;
            break;
        }
        if (!step)
        {
            /* Enter on the empty line left. */
            litryn_native_edit_stop line;
            size_t now = 0;
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity, target.anchor,
                                              &line) == LITRYN_OK &&
                  sweep_key(session, example, 2, &line, &line, sequence) &&
                  stop_now(session, &line, &now) && snapshot_target(session, now, now, &target));
        }
    }
    for (bool applied; undos; --undos)
    {
        CHECK(sweep_command(session, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, sequence,
                            &applied) &&
              applied);
    }
    bytes = litryn_editor_session_bytes(session, &after_length);
    CHECK(after_length == length && !memcmp(bytes, before, length));
    free(before);
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    return true;
}

/* Documents the sweep may find not laid out when opened: it loads no catalogue or variable fonts,
 * no fonts for maths and the scripts these set, and its build may run no Lua. */
static bool unloaded(const char *example)
{
    static const char *const names[] = {"copying.litryn",
                                        "ebook-river.litryn",
                                        "font-catalogue.litryn",
                                        "generated-report.litryn",
                                        "maths.litryn",
                                        "multilingual.litryn",
                                        "thai-line-breaking.litryn",
                                        "variable-fonts.litryn"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (!strcmp(example, names[i]))
        {
            return true;
        }
    }
    return false;
}

/* Every key in the paragraph starting at the stop `at`: at its start, middle and end, and Enter
 * and a letter over its first half and its whole text. */
static bool sweep_keys(litryn_editor_session *session, const char *example,
                       const litryn_native_edit_stop *at, litryn_u64 *sequence)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    litryn_native_edit_hit first, last;
    size_t id = 0;
    CHECK(stop_now(session, at, &id) &&
          litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
          litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK);
    if (litryn_native_edit_unit_range(snap.interaction, geometry.identity, id,
                                      LITRYN_NATIVE_EDIT_UNIT_PARAGRAPH, &first,
                                      &last) != LITRYN_OK ||
        first.outcome != LITRYN_NATIVE_EDIT_CARET || last.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        return true;
    }
    /* Its start, middle and end, the last two where they are others. */
    litryn_native_edit_stop carets[3] = {first.stop};
    size_t count = 1;
    const size_t start = first.stop.id, end = last.stop.id;
    const size_t middle = start < end ? start + (end - start) / 4 * 2 : start;
    if (middle != start && litryn_native_edit_stop_get(snap.interaction, geometry.identity, middle,
                                                       &carets[count]) == LITRYN_OK)
    {
        ++count;
    }
    if (end != start)
    {
        carets[count++] = last.stop;
    }
    for (size_t k = 0; k < count; ++k)
    {
        for (unsigned action = 1; action < SWEEP_ACTIONS; ++action)
        {
            CHECK(sweep_key(session, example, action, &carets[k], &carets[k], sequence) &&
                  (!k || action > 2 ||
                   sweep_key(session, example, action, &carets[0], &carets[k], sequence)));
        }
    }
    return true;
}

/* A cell's part of its group's text. */
typedef struct text_part
{
    size_t group, start, end;
} text_part;

static int part_order(const void *x, const void *y)
{
    const text_part *const a = x;
    const text_part *const b = y;
    return a->group != b->group   ? (a->group < b->group ? -1 : 1)
           : a->start != b->start ? (a->start < b->start ? -1 : 1)
                                  : (a->end > b->end) - (a->end < b->end);
}

/* Whether no two of `count` cells share a part of a text, a broken formula's pieces aside: so none
 * stands across a place where another begins or ends, which a selection may end at. */
static bool cells_apart(const litryn_native_edit *v, size_t count)
{
    text_part *const parts = malloc((count ? count : 1) * sizeof(*parts));
    CHECK(parts);
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_native_edit_cell c;
        CHECK(litryn_native_edit_read_cell(v, i, &c) == LITRYN_OK);
        parts[n] = (text_part){c.navigation_group, c.start, c.start + c.length};
        n += !c.continuation;
    }
    qsort(parts, n, sizeof(*parts), part_order);
    bool apart = true;
    for (size_t i = 1; i < n; ++i)
    {
        apart =
            apart && (parts[i].group != parts[i - 1].group || parts[i - 1].end <= parts[i].start);
    }
    free(parts);
    return apart;
}

static bool sweep_document(const char *path, size_t edges_wanted, size_t firsts_wanted,
                           size_t keys_wanted)
{
    FILE *file = fopen(path, "rb");
    CHECK(file);
    static char text[1 << 20];
    const size_t length = fread(text, 1, sizeof(text) - 1, file);
    CHECK(!ferror(file) && length < sizeof(text) - 1);
    fclose(file);
    const char *example = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 4127, &policy, text,
                                                  length, NULL, 0, NULL, &session) == LITRYN_OK);
    litryn_u64 sequence = 1;
    litryn_editor_receipt receipt;
    const litryn_editor_command trust = {.sequence = sequence++,
                                         .revision = litryn_editor_session_state(session).revision,
                                         .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(session, &trust, &receipt) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    opened_laid_out = report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK;
    if (!opened_laid_out && !unloaded(example))
    {
        /* Every other swept document is laid out when opened; one that is not has nothing to
         * sweep, and is a failure, never a skip. */
        fprintf(stderr, "FAIL %s: could not be laid out when opened (%s)\n", example,
                litryn_result_string(report.status));
        ++failures;
        litryn_editor_session_destroy(session);
        return true;
    }
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (!opened_laid_out || litryn_editor_session_snapshot(session, &snap) != LITRYN_OK ||
        !snap.interaction || litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
    {
        printf("SKIP %s: %s\n", example,
               opened_laid_out ? "no caret stops" : "not laid out without its fonts or Lua");
        litryn_editor_session_destroy(session);
        return true;
    }
    CHECK(cells_apart(snap.interaction, geometry.count));
    /* Every stop in order, and the boundaries where the target changes. */
    const size_t stops_max = geometry.count * 2;
    sweep_stop *stops = malloc(sizeof(*stops) * (stops_max ? stops_max : 1));
    CHECK(stops);
    size_t n = 0;
    for (size_t i = 0; i < stops_max; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) == LITRYN_OK)
        {
            stops[n++] = (sweep_stop){i, stop.target};
        }
    }
    size_t edges = 0;
    for (size_t i = 1; i < n; ++i)
    {
        edges += stops[i].target != stops[i - 1].target;
    }
    const size_t step = edges > edges_wanted ? (edges + edges_wanted - 1) / edges_wanted : 1;
    size_t edge = 0;
    for (size_t i = 1; i < n; ++i)
    {
        if (stops[i].target == stops[i - 1].target || edge++ % step || !deal())
        {
            continue;
        }
        const size_t from = stops[i >= 3 ? i - 3 : 0].id;
        const size_t to = stops[i + 2 < n ? i + 2 : n - 1].id;
        for (unsigned action = 0; action < SWEEP_BOUNDARY_ACTIONS; ++action)
        {
            CHECK(action == 3
                      ? sweep_edit(session, example, action, stops[i].id, stops[i].id, &sequence)
                      : sweep_edit(session, example, action, from, to, &sequence));
        }
    }
    /* The paragraphs' first stops, gathered first, in the text as it was given. */
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    litryn_native_edit_stop *firsts = malloc(sizeof(*firsts) * (n ? n : 1));
    CHECK(firsts);
    size_t paragraphs = 0, swept = 0;
    for (size_t i = 0; i < n; ++i)
    {
        bool starts = false;
        size_t logical = 0;
        if ((!i || stops[i].target != stops[i - 1].target) &&
            paragraph_start(session, stops[i].id, &starts, &logical) && starts)
        {
            CHECK(litryn_editor_session_snapshot(session, &snap) == LITRYN_OK &&
                  litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
                  litryn_native_edit_stop_get(snap.interaction, geometry.identity, stops[i].id,
                                              &firsts[paragraphs]) == LITRYN_OK);
            ++paragraphs;
        }
    }
    const size_t stride =
        paragraphs > firsts_wanted ? (paragraphs + firsts_wanted - 1) / firsts_wanted : 1;
    for (size_t i = 0; i < paragraphs; i += stride, ++swept)
    {
        size_t id = 0;
        CHECK(!deal() || (stop_now(session, &firsts[i], &id) &&
                          sweep_first_stop(session, example, id, firsts[i].logical, &sequence) &&
                          stop_now(session, &firsts[i], &id) &&
                          sweep_emptied(session, example, id, &sequence)));
    }
    const size_t keyed =
        paragraphs > keys_wanted ? (paragraphs + keys_wanted - 1) / keys_wanted : 1;
    for (size_t i = 0; i < paragraphs; i += keyed)
    {
        CHECK(!deal() || sweep_keys(session, example, &firsts[i], &sequence));
    }
    free(firsts);
    printf("%s: %zu stops, %zu of %zu boundaries, %zu of %zu paragraphs, %zu with every key\n",
           example, n, (edges + step - 1) / step, edges, swept, paragraphs,
           (paragraphs + keyed - 1) / keyed);
    free(stops);
    litryn_editor_session_destroy(session);
    return true;
}

int main(int argc, char **argv)
{
    /* Kept to the exit, so its live table stays reachable for the leak check. */
    static test_allocator_state fonts;
    CHECK(session_fonts(&fonts) && evaluates_control());
    bool table = false;
    size_t edges = SWEEP_EDGES, firsts = SWEEP_FIRSTS, keys = SWEEP_KEYS;
    int first = 1;
    for (; first < argc && !strncmp(argv[first], "--", 2); ++first)
    {
        if (!strcmp(argv[first], "--table"))
        {
            table = true;
        }
        else if (!strcmp(argv[first], "--verbose"))
        {
            verbose = true;
        }
        else if (!strcmp(argv[first], "--edges") && first + 1 < argc)
        {
            edges = strtoul(argv[++first], NULL, 10);
        }
        else if (!strcmp(argv[first], "--firsts") && first + 1 < argc)
        {
            firsts = strtoul(argv[++first], NULL, 10);
        }
        else if (!strcmp(argv[first], "--keys") && first + 1 < argc)
        {
            keys = strtoul(argv[++first], NULL, 10);
        }
        else if (!strcmp(argv[first], "--share") && first + 1 < argc)
        {
            CHECK(test_part(argv[++first], &share, &shares));
        }
    }
    CHECK(first < argc);
    for (int i = first; i < argc; ++i)
    {
        CHECK(sweep_document(argv[i], edges ? edges : SIZE_MAX, firsts ? firsts : SIZE_MAX,
                             keys ? keys : SIZE_MAX));
    }
    size_t missing = 0;
    for (size_t i = 0; i < row_count; ++i)
    {
        missing += rows[i].refusal == SWEEP_INTERNAL ? rows[i].count : 0;
    }
    if (table)
    {
        printf("| Refusal | Action | Structure pair | Count | First example |\n"
               "| --- | --- | --- | --- | --- |\n");
        for (size_t i = 0; i < row_count; ++i)
        {
            const sweep_row *r = &rows[i];
            printf("| %s | %s | %s | %zu | %s |\n", refusal_names[r->refusal],
                   action_names[r->action], r->pair, r->count, r->example);
        }
    }
    printf("%s edit sweep: %zu edits, %zu committed, %zu refused, %zu missing edits, %zu first "
           "stops, %zu paragraphs emptied, %zu failures\n",
           failures || (!table && missing) ? "FAIL" : "PASS", tried, committed, refused_count,
           missing, first_tried, emptied, failures);
    printf("%s keys: %zu tried, %zu did nothing, %zu refused, %zu of them with no reason\n",
           keys_unnamed ? "FAIL" : "PASS", keys_tried, keys_idle, keys_refused, keys_unnamed);
    litryn_font_opentype_destroy(session_native.fonts);
    return failures || (!table && (missing || keys_unnamed)) ? 1 : 0;
}
