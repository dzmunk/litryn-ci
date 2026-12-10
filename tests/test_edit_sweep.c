/* Every boundary between two texts of every given document, edited as a person edits it
 * (EDITING "The general edit"): a selection from inside the earlier text into the later one,
 * deleted, typed over and replaced by Enter, and Backspace at the later text's first stop. Each
 * edit either commits or is refused for a reason that is not a missing edit; a committed edit's
 * bytes hold no more problems than the bytes before it (an independent full lex, parse and
 * lowering), and Undo gives the bytes back exactly. --table prints every refusal by its reason
 * and the structure its selection crosses, the worklist of the general edit; --verbose each
 * refusal with the source around it. */
#include "test_editor_session.h"

#include "litryn/authored.h"
#include "litryn/syntax.h"

enum
{
    SWEEP_EDGES = 48, /* Boundaries tried in one document, spread evenly through it. */
    SWEEP_ROWS = 256,
    SWEEP_ACTIONS = 4,
};

static const char *const action_names[SWEEP_ACTIONS] = {"Delete", "type", "Enter", "Backspace"};

/* litryn_live_edit_refusal's names, in value order, then an unnamed refusal: the general
 * edit's check failing or a form it does not rewrite, which is a missing edit. */
enum
{
    SWEEP_INTERNAL = 4
};

static const char *const refusal_names[SWEEP_INTERNAL + 1] = {"none", "cell-boundary", "profile",
                                                              "source", "internal"};

typedef struct sweep_row
{
    unsigned refusal, action;
    char pair[96];
    size_t count;
    char example[64];
} sweep_row;

static sweep_row rows[SWEEP_ROWS];
static size_t row_count;
static size_t tried, committed, refused_count, failures;
static bool verbose; /* --verbose: each refusal with the source around its selection. */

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
    const size_t nodes = ok ? litryn_authored_result_node_count(authored) : 0;
    for (size_t i = 0; ok && i < nodes; ++i)
    {
        litryn_authored_node_info info;
        ok = litryn_authored_result_node(authored, (litryn_authored_handle){(litryn_u32)i},
                                         &info) == LITRYN_OK;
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
    /* As the editor makes a selection: its focus kept in its anchor's story. */
    litryn_native_edit_hit clamped;
    if (litryn_native_edit_clamp(snap.interaction, geometry.identity, anchor, focus, &clamped) !=
        LITRYN_OK)
    {
        return false;
    }
    focus = clamped.stop.id;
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

/* One edit at a boundary: its outcome recorded; committed, its bytes checked and undone. */
static bool sweep_edit(litryn_editor_session *session, const char *example, unsigned action,
                       size_t anchor, size_t focus, litryn_u64 *sequence)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK);
    litryn_live_edit_target target;
    if (report.phase != LITRYN_LIVE_READY || !snapshot_target(session, anchor, focus, &target))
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
    static const litryn_live_edit_action actions[SWEEP_ACTIONS] = {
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

static bool sweep_document(const char *path, size_t edges_wanted)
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
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (report.phase != LITRYN_LIVE_READY ||
        litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
    {
        printf("SKIP %s: no caret stops\n", example);
        litryn_editor_session_destroy(session);
        return true;
    }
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
        if (stops[i].target == stops[i - 1].target || edge++ % step)
        {
            continue;
        }
        const size_t from = stops[i >= 3 ? i - 3 : 0].id;
        const size_t to = stops[i + 2 < n ? i + 2 : n - 1].id;
        for (unsigned action = 0; action < SWEEP_ACTIONS; ++action)
        {
            CHECK(action == 3
                      ? sweep_edit(session, example, action, stops[i].id, stops[i].id, &sequence)
                      : sweep_edit(session, example, action, from, to, &sequence));
        }
    }
    printf("%s: %zu stops, %zu boundaries\n", example, n, edges);
    free(stops);
    litryn_editor_session_destroy(session);
    return true;
}

int main(int argc, char **argv)
{
    static test_allocation font_tracking[4096];
    test_allocator_state fonts = {.tracking = font_tracking, .tracking_capacity = 4096};
    CHECK(session_fonts(&fonts));
    bool table = false;
    size_t edges = SWEEP_EDGES;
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
    }
    for (int i = first; i < argc; ++i)
    {
        CHECK(sweep_document(argv[i], edges ? edges : SIZE_MAX));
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
    printf("%s edit sweep: %zu edits, %zu committed, %zu refused, %zu missing edits, %zu "
           "failures\n",
           failures || (!table && missing) ? "FAIL" : "PASS", tried, committed, refused_count,
           missing, failures);
    litryn_font_opentype_destroy(session_native.fonts);
    return failures || (!table && missing) ? 1 : 0;
}
