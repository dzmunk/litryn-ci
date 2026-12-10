/* Opt-in production/full-pair regression of the deletion stream (editor_delete.c) on the
 * authored frontend: each input is lexed, parsed and lowered, and its first Paragraph's
 * formatted text gives the stream its Text and domain, as the session's planners acquire them.
 * All materialization below belongs to the independent cold oracle. */
#include "work_sharing.h"
#include "authored_internal.h"
#include "authored_update.h"
#include "test.h"
#include "utf8proc.h"

#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SOURCE_ID UINT64_C(11104)
#define COUNT(values) (sizeof(values) / sizeof((values)[0]))

typedef struct stream_fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_sidecar *sidecar;
} stream_fixture;

static void fixture_destroy(stream_fixture *fixture)
{
    litryn_authored_sidecar_destroy(fixture->sidecar);
    litryn_authored_result_destroy(fixture->authored);
    litryn_syntax_tree_destroy(fixture->syntax);
    litryn_token_stream_destroy(fixture->tokens);
    litryn_source_destroy(fixture->source);
    *fixture = (stream_fixture){0};
}

static bool fixture_lower(stream_fixture *fixture, litryn_u64 revision)
{
    const litryn_allocator allocator = litryn_allocator_system();
    if (litryn_token_stream_lex(fixture->tokens, fixture->source, revision) != LITRYN_OK ||
        litryn_syntax_tree_parse(fixture->syntax, fixture->source, fixture->tokens, revision) !=
            LITRYN_OK ||
        litryn_authored_update_initialize(allocator, fixture->source, fixture->syntax,
                                          (litryn_source_id){SOURCE_ID}, &fixture->authored,
                                          &fixture->sidecar, NULL) != LITRYN_OK)
    {
        return false;
    }
    return true;
}

static bool fixture_build(stream_fixture *fixture, const void *bytes, size_t length)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *fixture = (stream_fixture){0};
    if (litryn_source_create(allocator, bytes, length, &fixture->source) != LITRYN_OK ||
        litryn_token_stream_create(allocator, &fixture->tokens) != LITRYN_OK ||
        litryn_syntax_tree_create(allocator, &fixture->syntax) != LITRYN_OK)
    {
        return false;
    }
    return fixture_lower(fixture, 1);
}

/* The source-first Paragraph of the lowered document, if it has one. */
static bool first_paragraph(const stream_fixture *f, litryn_authored_handle *out)
{
    bool found = false;
    size_t first = SIZE_MAX;
    for (size_t i = 0; i < litryn_authored_result_node_count(f->authored); ++i)
    {
        const litryn_authored_handle node = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(f->authored, node, &info) != LITRYN_OK ||
            info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            continue;
        }
        for (size_t o = 0; o < info.origin_count; ++o)
        {
            litryn_authored_origin origin;
            if (litryn_authored_result_origin(f->authored, node, o, &origin) == LITRYN_OK &&
                origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && origin.source_entry == 0 &&
                origin.start < first)
            {
                first = origin.start;
                *out = node;
                found = true;
            }
        }
    }
    return found;
}

/* The formatted text of `request`'s Paragraph in the root Content (its projection owned by the
 * caller), as the session's planners acquire it. */
static litryn_result root_paragraph_text(const litryn_authored_paragraph_text_request *request,
                                         litryn_authored_formatted_text *context,
                                         litryn_authored_edit_capability *capability,
                                         litryn_authored_edit_measurement *work)
{
    litryn_authored_handle content;
    const litryn_result status = litryn_authored_result_root_content(request->result, &content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_content_scope scope = {
        .content = content, .records = SIZE_MAX, .bytes = SIZE_MAX};
    return litryn_authored_formatted_text_query(litryn_allocator_system(), request, &scope, context,
                                                capability, work);
}

/* The first Paragraph's formatted text (its projection owned by the caller), as the session's
 * planners acquire it. */
static litryn_result paragraph_text(const stream_fixture *f, litryn_authored_handle paragraph,
                                    litryn_authored_formatted_text *context,
                                    litryn_authored_edit_capability *capability)
{
    const litryn_authored_paragraph_text_request request = {
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .source_id = {SOURCE_ID},
        .expected_revision = litryn_source_revision(f->source),
        .expected_length = litryn_source_length(f->source),
        .paragraph = paragraph,
        .text = litryn_authored_handle_null()};
    litryn_authored_edit_measurement work;
    return root_paragraph_text(&request, context, capability, &work);
}

/* Oracle assertion failures terminate normally; successful paths release every fixture. */
static _Noreturn void assertion_failed(const char *expression, int line)
{
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, line, expression);
    exit(EXIT_FAILURE);
}

#undef CHECK
#define CHECK(expression) \
    do \
    { \
        if (!(expression)) \
        { \
            assertion_failed(#expression, __LINE__); \
        } \
    } while (0)

static bool allocation_armed;
static size_t comparison_count;
static size_t forbidden_allocations;
// NOLINTNEXTLINE(bugprone-reserved-identifier): required GNU/wasm linker wrap spelling.
litryn_result __real_litryn_allocate(litryn_allocator, size_t, size_t, void **);
// NOLINTNEXTLINE(bugprone-reserved-identifier): required GNU/wasm linker wrap spelling.
litryn_result __wrap_litryn_allocate(litryn_allocator, size_t, size_t, void **);

// NOLINTNEXTLINE(bugprone-reserved-identifier): required GNU/wasm linker wrap spelling.
litryn_result __wrap_litryn_allocate(litryn_allocator a, size_t n, size_t alignment, void **out)
{
    if (allocation_armed)
    {
        ++forbidden_allocations;
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    return __real_litryn_allocate(a, n, alignment, out);
}

typedef struct scan_input
{
    stream_fixture f;
    litryn_authored_handle text;
    litryn_authored_delete_domain domain;
} scan_input;

typedef struct oracle_scalar
{
    utf8proc_int32_t value;
    size_t start, end;
    bool boundary, soft, explicit_space;
} oracle_scalar;

typedef litryn_result (*scan_fn)(const litryn_source *, litryn_u64, const litryn_authored_result *,
                                 litryn_authored_handle, litryn_authored_delete_domain, size_t,
                                 bool, litryn_editor_delete_selection *,
                                 litryn_editor_delete_measurement *);

static bool input_finish(scan_input *in)
{
    stream_fixture *f = &in->f;
    const litryn_u64 rev = litryn_source_revision(f->source);
    const size_t length = litryn_source_length(f->source);
    litryn_authored_handle paragraph;
    CHECK(first_paragraph(f, &paragraph));
    litryn_authored_formatted_text context;
    litryn_authored_edit_capability text_capability;
    CHECK(paragraph_text(f, paragraph, &context, &text_capability) == LITRYN_OK);
    CHECK(text_capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    const size_t caret = context.visible_start;
    in->text = context.visible_start_text;
    litryn_authored_profile_projection_destroy(context.projection);
    const litryn_authored_paragraph_text_request request = {
        .source = f->source,
        .syntax = f->syntax,
        .result = f->authored,
        .source_id = {SOURCE_ID},
        .expected_revision = rev,
        .expected_length = length,
        .paragraph = paragraph,
        .text = in->text,
        .selection = {caret, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    CHECK(litryn_authored_delete_domain_query(litryn_allocator_system(), &request, &in->domain,
                                              &capability, &work) == LITRYN_OK);
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        fprintf(stderr, "domain acquisition refused: capability=%d bytes=%zu\n", (int)capability,
                length);
    CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    return true;
}

static bool input_build(scan_input *in, const void *bytes, size_t length, size_t split)
{
    CHECK(fixture_build(&in->f, bytes, length));
    if (split != 0)
    {
        stream_fixture *f = &in->f;
        litryn_authored_sidecar_destroy(f->sidecar);
        litryn_authored_result_destroy(f->authored);
        const litryn_source_edit a = {split, 1, "!", 1};
        const litryn_source_edit b = {split, length - split, (const unsigned char *)bytes + split,
                                      length - split};
        CHECK(litryn_source_apply(f->source, 1, &a, 1) == LITRYN_OK);
        CHECK(litryn_source_apply(f->source, 2, &b, 1) == LITRYN_OK);
        CHECK(fixture_lower(f, 3));
    }
    return input_finish(in);
}

static litryn_result invoke(scan_fn fn, const scan_input *in, size_t caret, bool backward,
                            litryn_editor_delete_selection *out,
                            litryn_editor_delete_measurement *work)
{
    allocation_armed = true;
    const litryn_result status =
        fn(in->f.source, litryn_source_revision(in->f.source), in->f.authored, in->text, in->domain,
           caret, backward, out, work);
    allocation_armed = false;
    return status;
}

static bool same(litryn_editor_delete_selection a, litryn_editor_delete_selection b)
{
    return a.outcome == b.outcome && a.start == b.start && a.end == b.end &&
           a.retained_prefix == b.retained_prefix;
}

static bool collect(const scan_input *in, oracle_scalar **out, size_t *count)
{
    const size_t length = litryn_source_length(in->f.source);
    oracle_scalar *list = calloc(length + 1, sizeof(*list));
    CHECK(list != NULL);
    size_t n = 0;
    size_t fragments = 0;

    CHECK(litryn_authored_result_text_fragment_count(in->f.authored, in->text, &fragments) ==
          LITRYN_OK);

    for (size_t i = 0; i < fragments; ++i)
    {
        litryn_authored_text_fragment f;
        CHECK(litryn_authored_result_text_fragment(in->f.authored, in->text, i, &f) == LITRYN_OK);
        unsigned char *bytes = malloc(f.origin.length);
        CHECK(bytes != NULL);
        CHECK(litryn_source_copy(in->f.source, litryn_source_revision(in->f.source), f.origin.start,
                                 f.origin.length, bytes) == LITRYN_OK);
        for (size_t at = 0; at < f.origin.length;)
        {
            utf8proc_int32_t scalar;
            size_t width;
            if (f.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                const size_t left = f.origin.length - at;
                const utf8proc_ssize_t got =
                    utf8proc_iterate(bytes + at, (utf8proc_ssize_t)(left < 4 ? left : 4), &scalar);
                CHECK(got > 0);
                width = (size_t)got;
            }
            else
            {
                scalar = f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ? ' '
                                                                        : (utf8proc_int32_t)f.value;
                width = f.origin.length;
            }
            const size_t start = f.origin.start + at;
            const size_t end = start + width;
            if (start >= in->domain.start + in->domain.suppressed_prefix &&
                end <= in->domain.end - in->domain.suppressed_suffix)
            {
                const bool soft = f.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
                const bool explicit_space = f.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE;
                /* Cold array oracle: combine adjacent fragment-edge ordinary
                 * records, then independently segment the finished logical array. */
                if (at == 0 && n != 0 && scalar == ' ' && !explicit_space &&
                    list[n - 1].value == ' ' && !list[n - 1].explicit_space &&
                    list[n - 1].end == start)
                {
                    list[n - 1].end = end;
                    list[n - 1].soft = list[n - 1].soft || soft;
                }
                else
                {
                    list[n++] = (oracle_scalar){scalar, start, end, false, soft, explicit_space};
                }
            }
            at += width;
        }
        free(bytes);
    }
    *out = list;
    *count = n;
    return true;
}

/* Cold array normalization: HardBreak owns adjoining ordinary formatting.
 * Raw official-vector fixtures can also contain literal LF. Keep their original
 * scalars for the official boundary oracle, then apply this source representation. */
static size_t normalize_breaks(oracle_scalar *v, size_t n)
{
    size_t out = 0;
    for (size_t i = 0; i < n; ++i)
    {
        oracle_scalar scalar = v[i];
        if (scalar.value == '\n' && !scalar.soft)
        {
            if (out != 0 && v[out - 1].value == ' ' && !v[out - 1].explicit_space &&
                v[out - 1].end == scalar.start)
                scalar.start = v[--out].start;
            while (i + 1 < n && v[i + 1].value == ' ' && !v[i + 1].explicit_space &&
                   scalar.end == v[i + 1].start)
                scalar.end = v[++i].end;
        }
        v[out++] = scalar;
    }
    return out;
}

static void segment(oracle_scalar *v, size_t n)
{
    utf8proc_int32_t state = 0;
    for (size_t i = 0; i < n; ++i)
        v[i].boundary =
            i == 0 || utf8proc_grapheme_break_stateful(v[i - 1].value, v[i].value, &state);
}

/* Full independent survivor segmentation: no stop-after-seam shortcut. */
static litryn_editor_delete_selection expected(const oracle_scalar *v, size_t n, size_t index,
                                               bool backward)
{
    litryn_editor_delete_selection out = {.outcome = LITRYN_EDITOR_DELETE_EDGE};
    if (index < n && !v[index].boundary)
    {
        out.outcome = LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY;
        return out;
    }
    if ((backward && index == 0) || (!backward && index == n))
    {
        return out;
    }
    size_t a = index;
    size_t b = index;
    if (backward)
    {
        do
        {
            --a;
        } while (!v[a].boundary);
    }
    else
    {
        do
        {
            ++b;
        } while (b < n && !v[b].boundary);
    }
    out.start = v[a].start;
    out.end = v[b - 1].end;
    out.retained_prefix = a != 0;
    out.outcome = LITRYN_EDITOR_DELETE_SELECTED;
    utf8proc_int32_t state = 0;
    utf8proc_int32_t prev = 0;
    bool have = false, seam = true, horizontal = true, segment = true, soft = false, valid = true;
    for (size_t i = 0; i < n; ++i)
    {
        if (a <= i && i < b)
        {
            continue;
        }
        const bool boundary = !have || utf8proc_grapheme_break_stateful(prev, v[i].value, &state);
        if (i == b)
        {
            seam = boundary;
        }
        have = true;
        prev = v[i].value;
        if (v[i].soft)
        {
            if (segment)
            {
                valid = false;
            }
            segment = true;
            soft = true;
        }
        else if (v[i].explicit_space || (v[i].value != ' ' && v[i].value != '\t'))
        {
            horizontal = false;
            segment = false;
        }
    }
    if (!seam)
    {
        out.outcome = LITRYN_EDITOR_DELETE_MERGED_SEAM;
    }
    else if (horizontal || !valid || (soft && segment))
    {
        out.outcome = LITRYN_EDITOR_DELETE_UNREPRESENTABLE;
    }
    return out;
}

static bool compare_at(const scan_input *in, size_t caret, bool backward,
                       const litryn_editor_delete_selection *oracle)
{
    ++comparison_count;
    litryn_editor_delete_selection a;
    litryn_editor_delete_selection b;
    litryn_editor_delete_selection c;
    litryn_editor_delete_measurement ma;
    litryn_editor_delete_measurement mb;
    litryn_editor_delete_measurement mc;
    litryn_test_observed_traversed = litryn_test_reference_traversed = 0;
    litryn_test_observed_decoded_scalars = litryn_test_reference_decoded_scalars = 0;
    CHECK(invoke(litryn_editor_delete_select, in, caret, backward, &a, &ma) == LITRYN_OK);
    CHECK(invoke(litryn_test_reference_select, in, caret, backward, &b, &mb) == LITRYN_OK);
    CHECK(invoke(litryn_test_observed_select, in, caret, backward, &c, &mc) == LITRYN_OK);
    CHECK(same(a, b) && same(a, c));
    if (oracle != NULL)
    {
        if (!same(c, *oracle))
            fprintf(stderr, "caret=%zu backward=%d actual=%d/%zu/%zu/%d oracle=%d/%zu/%zu/%d\n",
                    caret, backward, c.outcome, c.start, c.end, c.retained_prefix, oracle->outcome,
                    oracle->start, oracle->end, oracle->retained_prefix);
        CHECK(same(c, *oracle));
    }
    CHECK(forbidden_allocations == 0);
    CHECK(ma.original.bytes_decoded == mb.original.bytes_decoded &&
          ma.surviving.bytes_decoded == mb.surviving.bytes_decoded &&
          ma.original.scalars_emitted == mb.original.scalars_emitted &&
          ma.surviving.scalars_emitted == mb.surviving.scalars_emitted &&
          ma.original.fragments_visited == mb.original.fragments_visited &&
          ma.surviving.fragments_visited == mb.surviving.fragments_visited &&
          ma.original.bytes_decoded == mc.original.bytes_decoded &&
          ma.surviving.bytes_decoded == mc.surviving.bytes_decoded &&
          ma.original.scalars_emitted == mc.original.scalars_emitted &&
          ma.surviving.scalars_emitted == mc.surviving.scalars_emitted &&
          ma.original.spans_visited == mb.original.spans_visited &&
          ma.surviving.spans_visited == mb.surviving.spans_visited &&
          ma.original.spans_visited == mc.original.spans_visited &&
          ma.surviving.spans_visited == mc.surviving.spans_visited &&
          ma.state_bytes == mb.state_bytes && ma.state_bytes == mc.state_bytes &&
          ma.original.fragments_visited == mc.original.fragments_visited &&
          ma.surviving.fragments_visited == mc.surviving.fragments_visited &&
          litryn_test_observed_traversed == litryn_test_reference_traversed &&
          litryn_test_observed_decoded_scalars == litryn_test_reference_decoded_scalars);
    CHECK(mc.original.boundary_calls == ma.original.boundary_calls &&
          ma.original.boundary_calls <= mb.original.boundary_calls &&
          mc.surviving.boundary_calls == ma.surviving.boundary_calls &&
          ma.surviving.boundary_calls <= mb.surviving.boundary_calls);
    return true;
}

/* Scalar indexes come from the independent cold oracle, never byte offsets. */
static bool check_calls(const scan_input *in, const oracle_scalar *v, size_t n, size_t caret,
                        bool backward, litryn_editor_delete_selection want)
{
    if (want.outcome == LITRYN_EDITOR_DELETE_EDGE ||
        want.outcome == LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY)
    {
        return true;
    }
    size_t a = 0;
    size_t b = 0;
    while (a < n && v[a].start != want.start)
    {
        ++a;
    }
    while (b < n && v[b].end != want.end)
    {
        ++b;
    }
    CHECK(a < n && b < n);
    ++b;
    CHECK(b > a && b <= n);
    const size_t m = n - (b - a);
    litryn_editor_delete_selection old;
    litryn_editor_delete_selection survivor;
    litryn_editor_delete_pass_measurement om;
    litryn_editor_delete_pass_measurement sm;
    allocation_armed = true;
    CHECK(litryn_editor_delete_discover(in->f.source, litryn_source_revision(in->f.source),
                                        in->f.authored, in->text, in->domain, caret, backward, &old,
                                        &om) == LITRYN_OK);
    CHECK(old.outcome == LITRYN_EDITOR_DELETE_SELECTED && old.start == want.start &&
          old.end == want.end);
    CHECK(litryn_editor_delete_survivors(in->f.source, litryn_source_revision(in->f.source),
                                         in->f.authored, in->text, in->domain, old, &survivor,
                                         &sm) == LITRYN_OK);
    allocation_armed = false;
    CHECK(same(survivor, want) && forbidden_allocations == 0);
    CHECK(om.boundary_calls == (b < n ? b : n - 1));
    CHECK(sm.boundary_calls == (a != 0 && b < n ? a : 0));
    litryn_editor_delete_measurement ref;
    CHECK(invoke(litryn_test_full_pair_select, in, caret, backward, &survivor, &ref) == LITRYN_OK);
    CHECK(same(survivor, want));
    CHECK(ref.original.boundary_calls == n - 1 && ref.surviving.boundary_calls == (m ? m - 1 : 0));
    return true;
}

static bool check_input(const void *bytes, size_t length, size_t split)
{
    scan_input in;
    CHECK(input_build(&in, bytes, length, split));
    oracle_scalar *v;
    size_t n;
    CHECK(collect(&in, &v, &n));
    n = normalize_breaks(v, n);
    segment(v, n);
    for (size_t i = 0; i <= n; ++i)
    {
        for (size_t direction = 0; direction < 2; ++direction)
        {
            const litryn_editor_delete_selection want = expected(v, n, i, direction != 0);
            CHECK(compare_at(&in, i == n ? in.domain.end - in.domain.suppressed_suffix : v[i].start,
                             direction != 0, &want));
            CHECK(check_calls(&in, v, n,
                              i == n ? in.domain.end - in.domain.suppressed_suffix : v[i].start,
                              direction != 0, want));
        }
    }
    CHECK(litryn_source_compact(in.f.source, litryn_source_revision(in.f.source)) == LITRYN_OK);
    CHECK(compare_at(&in, in.domain.start + in.domain.suppressed_prefix, false, NULL));
    litryn_editor_delete_selection sentinel = {.start = 777};
    litryn_editor_delete_measurement mw = {.state_bytes = 777};
    CHECK(litryn_test_observed_select(in.f.source, 999, in.f.authored, in.text, in.domain,
                                      in.domain.start, false, &sentinel,
                                      &mw) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(sentinel.start == 777 && mw.state_bytes == 777);
    free(v);
    fixture_destroy(&in.f);
    return true;
}

static bool correctness(void)
{
    static const char *const texts[] = {"Hello   \n    world",
                                        "Hello \r\n world",
                                        "Hello\r\tworld",
                                        "a      b",
                                        "a\t \tb",
                                        "a  \xcc\x81"
                                        "b",
                                        "🇦  🇧",
                                        "a X b",
                                        "a  \\space{}  b",
                                        "\\document\na  b ",
                                        "a\\space{}\\space{}b",
                                        "a\\space{}\xcc\x81"
                                        "b",
                                        "a\\space{}",
                                        "\\space{}",
                                        "🇦\\space{}🇧",
                                        "a\\newline{}b",
                                        "a  \\newline{}  b",
                                        "a\\newline{}\\newline{}b",
                                        "a\\space{}\\newline{}\\space{}b",
                                        "  abc  ",
                                        "abc ",
                                        "abc",
                                        "æøåÆØÅ é a\xcc\x8a z",
                                        "ά й نَّ שָ क्\xe2\x80\x8dष का 한 각 中文 ไทย z",
                                        "🇦 🇧",
                                        "🇦🇧 🇨🇩🇪🇫🇬",
                                        "👩🏽‍💻 ✈️ z",
                                        "\xcc\x81\xcc\x82 a",
                                        "a\\*\xcc\x81z",
                                        "a\n\xcc\x81z",
                                        "a\r\xcc\x81z",
                                        "a\r\n\xcc\x81z",
                                        "a\nb",
                                        "a \nb",
                                        "a\n b",
                                        "a\nb\nc",
                                        "a!? [z] y",
                                        "a\t b",
                                        "a\xc2\xa0\xe3\x80\x80\xe2\x80\x8d z",
                                        "a\xee\x80\x80\xcd\xb8z",
                                        "\\document\na\xcc\x8a ",
                                        "\\document\næøå z ",
                                        "\\document\na b ",
                                        "\\document\na\\*\xcc\x81z "};
    for (size_t i = 0; i < COUNT(texts); ++i)
    {
        CHECK(check_input(texts[i], strlen(texts[i]), 0));
    }
    const char *generic[] = {"\\paragraph{}", "\\paragraph{a b}", "\\paragraph{a}"};
    for (size_t i = 0; i < COUNT(generic); ++i)
    {
        /* A generic command's body is no Paragraph the stream reads. */
        stream_fixture f;
        CHECK(fixture_build(&f, generic[i], strlen(generic[i])));
        litryn_authored_handle paragraph;
        if (first_paragraph(&f, &paragraph))
        {
            litryn_authored_formatted_text context = {0};
            litryn_authored_edit_capability capability;
            CHECK(paragraph_text(&f, paragraph, &context, &capability) == LITRYN_OK);
            if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                litryn_authored_profile_projection_destroy(context.projection);
            }
            CHECK(capability != LITRYN_AUTHORED_EDIT_CAPABLE);
        }
        fixture_destroy(&f);
    }
    const unsigned char nul[] = {'a', 0, 1, 0x7f, 'z'};
    CHECK(check_input(nul, sizeof(nul), 0));
    const char *pieces = "a\\*\xcc\x81z\r\nq";
    for (size_t i = 1; i < strlen(pieces); ++i)
    {
        CHECK(check_input(pieces, strlen(pieces), i));
    }
    const unsigned char invalid[][8] = {
        {'a', 'b', 'c', 0xff, 'z'}, {0xff, 'a', 'b'},        {'a', 0xc0, 0x80, 'z'},
        {'a', 0xe0, 0x80, 0x80},    {'a', 0xed, 0xa0, 0x80}, {'a', 0xf4, 0x90, 0x80, 0x80},
        {'a', 'z', 0xc2},           {'a', 'z', 0xe2, 0x82},  {'a', 'z', 0xf0, 0x9f, 0x98}};
    const size_t lengths[] = {5, 3, 4, 4, 4, 5, 3, 4, 5};
    for (size_t i = 0; i < COUNT(invalid); ++i)
    {
        scan_input in;
        CHECK(input_build(&in, invalid[i], lengths[i], lengths[i] - 1));
        CHECK(compare_at(&in, in.domain.start + in.domain.suppressed_prefix, false, NULL));
        litryn_editor_delete_selection selected;
        litryn_editor_delete_measurement m;
        CHECK(invoke(litryn_test_observed_select, &in, in.domain.start, false, &selected, &m) ==
              LITRYN_OK);
        CHECK(selected.outcome == LITRYN_EDITOR_DELETE_NONINTERACTIVE);
        fixture_destroy(&in.f);
    }
    printf("{\"test\":\"correctness\",\"allocation_calls\":0,\"cases\":%zu,\"state_bytes\":%zu}\n",
           comparison_count, litryn_test_observed_state_bytes());
    return true;
}

/* Raw builder avoids interpreting official Unicode vectors as markup. */
static bool raw_input_split(scan_input *in, const unsigned char *bytes, size_t length, size_t split)
{
    *in = (scan_input){0};
    litryn_authored_builder b;
    const litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, bytes, length, &in->f.source) == LITRYN_OK);
    CHECK(litryn_authored_builder_init(&b, a) == LITRYN_OK);
    litryn_u32 source;
    litryn_u32 group;
    litryn_u32 origin;
    CHECK(litryn_authored_builder_add_source(
              &b, (litryn_authored_source_entry){{SOURCE_ID}, 1, length}, &source) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin_group(&b, source, 0, length, &group) == LITRYN_OK);
    CHECK(litryn_authored_builder_add_origin(&b, group, 0, length, LITRYN_AUTHORED_ORIGIN_WHOLE, 0,
                                             &origin) == LITRYN_OK);
    litryn_authored_builder_links links = {.origins = &origin, .origin_count = 1};
    litryn_authored_fragment_record fragments[2] = {
        {origin, LITRYN_AUTHORED_INDEX_NONE, 0, LITRYN_AUTHORED_TEXT_LITERAL_BYTES}};
    if (split != 0)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_u32 part;
            CHECK(litryn_authored_builder_add_origin(
                      &b, group, i ? split : 0, i ? length - split : split,
                      LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT, 0, &part) == LITRYN_OK);
            fragments[i] = (litryn_authored_fragment_record){part, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                             LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
        }
    }
    CHECK(litryn_authored_builder_add_text(&b, fragments, split ? 2u : 1u, &links, &in->text) ==
          LITRYN_OK);
    litryn_authored_handle paragraph;
    litryn_authored_handle content;
    litryn_authored_handle root;
    links.children = &in->text;
    links.child_count = 1;
    CHECK(litryn_authored_builder_add_plain(&b, LITRYN_AUTHORED_PARAGRAPH, &links, &paragraph) ==
          LITRYN_OK);
    links.children = &paragraph;
    CHECK(litryn_authored_builder_add_plain(&b, LITRYN_AUTHORED_CONTENT, &links, &content) ==
          LITRYN_OK);
    const litryn_authored_reference reference = {LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT, content};
    links.children = &content;
    links.references = &reference;
    links.reference_count = 1;
    CHECK(litryn_authored_builder_add_document(&b, (litryn_authored_document_payload){0}, &links,
                                               &root) == LITRYN_OK);
    CHECK(litryn_authored_builder_set_root(&b, root) == LITRYN_OK);
    CHECK(litryn_authored_builder_finish(&b, &in->f.authored) == LITRYN_OK);
    litryn_authored_builder_destroy(&b);
    in->domain = (litryn_authored_delete_domain){.end = length};
    return true;
}

static bool official(void)
{
    scan_input broken;
    const unsigned char broken_bytes[] = {'a', 0xc3, 0xa9, 'z'};
    CHECK(raw_input_split(&broken, broken_bytes, sizeof(broken_bytes), 2));
    litryn_editor_delete_selection rejected;
    litryn_editor_delete_measurement work;
    CHECK(invoke(litryn_test_observed_select, &broken, 0, false, &rejected, &work) == LITRYN_OK);
    CHECK(rejected.outcome == LITRYN_EDITOR_DELETE_NONINTERACTIVE);
    fixture_destroy(&broken.f);
    FILE *file = fopen("tests/unicode/data/GraphemeBreakTest.txt", "rb");
    CHECK(file != NULL);
    char line[8192];
    size_t vectors = 0;
    size_t positions = 0;
    size_t nonbreaks = 0;
    size_t direction_cases = 0;
    while (fgets(line, sizeof(line), file) != NULL)
    {
        CHECK(strchr(line, '\n') != NULL || feof(file));
        char *at = line;
        while (*at == ' ' || *at == '\t')
        {
            ++at;
        }
        if (*at == '#' || *at == '\n' || *at == 0)
        {
            continue;
        }
        unsigned char bytes[8192];
        bool breaks[2048];
        size_t n = 0;
        size_t length = 0;
        for (;;)
        {
            CHECK(n < COUNT(breaks));
            CHECK(strncmp(at, "\xc3\xb7", 2) == 0 || strncmp(at, "\xc3\x97", 2) == 0);
            breaks[n] = strncmp(at, "\xc3\xb7", 2) == 0;
            ++positions;
            if (!breaks[n])
            {
                ++nonbreaks;
            }
            at += 2;
            while (*at == ' ' || *at == '\t')
            {
                ++at;
            }
            if (*at == '#' || *at == '\n' || *at == 0)
            {
                break;
            }
            char *end;
            const unsigned long scalar = strtoul(at, &end, 16);
            CHECK(end != at && scalar <= 0x10ffffUL && length <= sizeof(bytes) - 4);
            const utf8proc_ssize_t width =
                utf8proc_encode_char((utf8proc_int32_t)scalar, bytes + length);
            CHECK(width > 0);
            length += (size_t)width;
            ++n;
            at = end;
            while (*at == ' ' || *at == '\t')
            {
                ++at;
            }
        }
        scan_input in;
        CHECK(raw_input_split(&in, bytes, length, 0));
        oracle_scalar *v;
        size_t count;
        CHECK(collect(&in, &v, &count));
        CHECK(n == count && breaks[n]);
        segment(v, n);
        for (size_t i = 0; i <= n; ++i)
        {
            if (i < n)
            {
                CHECK(v[i].boundary == breaks[i]);
            }
        }
        n = normalize_breaks(v, n);
        segment(v, n);
        direction_cases += (n + 1) * 2;
        for (size_t i = 0; i <= n; ++i)
        {
            for (size_t dir = 0; dir < 2; ++dir)
            {
                const litryn_editor_delete_selection want = expected(v, n, i, dir != 0);
                CHECK(compare_at(&in, i == n ? length : v[i].start, dir != 0, &want));
                CHECK(check_calls(&in, v, n, i == n ? length : v[i].start, dir != 0, want));
            }
        }
        free(v);
        fixture_destroy(&in.f);
        ++vectors;
    }
    CHECK(fclose(file) == 0);
    CHECK(vectors == 853 && positions == 3061 && nonbreaks == 661);
    printf("{\"test\":\"official_adapter\",\"vectors\":%zu,\"positions\":%zu,\"nonbreaks\":%zu,"
           "\"direction_cases\":%zu}\n",
           vectors, positions, nonbreaks, direction_cases);
    return true;
}

/* Acquiring a canonical projection allocates. The trap covers only the
 * segmentation calls, after acquisition, and the projection outlives every call. */
static bool projected_input(scan_input *in, const char *bytes,
                            litryn_authored_profile_projection **owned)
{
    *in = (scan_input){0};
    CHECK(fixture_build(&in->f, bytes, strlen(bytes)));
    litryn_authored_handle paragraph;
    CHECK(first_paragraph(&in->f, &paragraph));
    const litryn_authored_paragraph_text_request request = {.source = in->f.source,
                                                            .syntax = in->f.syntax,
                                                            .result = in->f.authored,
                                                            .source_id = {SOURCE_ID},
                                                            .expected_revision = 1,
                                                            .expected_length = strlen(bytes),
                                                            .paragraph = paragraph,
                                                            .text = litryn_authored_handle_null()};
    litryn_authored_formatted_text context;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    CHECK(root_paragraph_text(&request, &context, &capability, &work) == LITRYN_OK);
    CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    CHECK(work.profile_allocation_calls > 0);
    *owned = context.projection;
    in->text = context.visible_start_text;
    in->domain = (litryn_authored_delete_domain){
        .start = context.paragraph.start,
        .end = context.paragraph.start + context.paragraph.length,
        .suppressed_prefix = context.visible_start - context.paragraph.start,
        .suppressed_suffix =
            context.paragraph.start + context.paragraph.length - context.visible_end,
        .projection = context.projection};
    return true;
}

static void same_pass(litryn_editor_delete_pass_measurement a,
                      litryn_editor_delete_pass_measurement b, bool equal_pairs)
{
    CHECK(a.bytes_decoded == b.bytes_decoded && a.spans_visited == b.spans_visited &&
          a.fragments_visited == b.fragments_visited && a.scalars_emitted == b.scalars_emitted);
    CHECK(equal_pairs ? a.boundary_calls == b.boundary_calls
                      : a.boundary_calls <= b.boundary_calls);
}

typedef litryn_result (*boundary_fn)(const litryn_source *, litryn_u64,
                                     const litryn_authored_profile_projection *, size_t, size_t,
                                     size_t, bool, bool, litryn_editor_boundary_outcome *, size_t *,
                                     litryn_editor_delete_pass_measurement *);

static void navigation_check(const scan_input *in, size_t caret, bool backward, bool resolve,
                             litryn_editor_boundary_outcome want, size_t position, size_t decoded,
                             size_t scalars)
{
    const boundary_fn functions[] = {
        litryn_editor_boundary_query, litryn_test_observed_boundary_query,
        litryn_test_reference_boundary_query, litryn_test_full_pair_boundary_query};
    litryn_editor_delete_pass_measurement first = {0};
    for (size_t i = 0; i < COUNT(functions); ++i)
    {
        litryn_editor_boundary_outcome outcome;
        size_t actual = 777;
        litryn_editor_delete_pass_measurement work;
        allocation_armed = true;
        CHECK(functions[i](in->f.source, litryn_source_revision(in->f.source),
                           in->domain.projection, in->domain.start + in->domain.suppressed_prefix,
                           in->domain.end - in->domain.suppressed_suffix, caret, backward, resolve,
                           &outcome, &actual, &work) == LITRYN_OK);
        allocation_armed = false;
        CHECK(outcome == want && actual == (want == LITRYN_EDITOR_BOUNDARY_FOUND ? position : 777));
        CHECK(work.bytes_decoded == decoded && work.scalars_emitted == scalars);
        CHECK(work.boundary_calls == (scalars ? scalars - 1 : 0));
        if (i == 0)
            first = work;
        else
            same_pass(first, work, true);
        CHECK(forbidden_allocations == 0);
    }
}

typedef litryn_result (*range_fn)(const litryn_source *, litryn_u64, const litryn_authored_result *,
                                  litryn_authored_handle, litryn_authored_delete_domain, size_t,
                                  size_t, litryn_editor_delete_selection *,
                                  litryn_editor_delete_pass_measurement *);
typedef litryn_result (*survivor_fn)(const litryn_source *, litryn_u64,
                                     const litryn_authored_result *, litryn_authored_handle,
                                     litryn_authored_delete_domain, litryn_editor_delete_selection,
                                     litryn_editor_delete_selection *,
                                     litryn_editor_delete_pass_measurement *);

static void range_check(const scan_input *in, size_t start, size_t end,
                        litryn_editor_delete_outcome outcome, size_t decoded,
                        size_t original_scalars, size_t surviving_scalars, bool retained)
{
    const range_fn ranges[] = {
        litryn_editor_delete_validate_range, litryn_test_observed_validate_range,
        litryn_test_reference_validate_range, litryn_test_full_pair_validate_range};
    const survivor_fn survivors[] = {litryn_editor_delete_survivors, litryn_test_observed_survivors,
                                     litryn_test_reference_survivors,
                                     litryn_test_full_pair_survivors};
    litryn_editor_delete_pass_measurement first = {0};
    litryn_editor_delete_pass_measurement first_survivor = {0};
    for (size_t i = 0; i < COUNT(ranges); ++i)
    {
        litryn_editor_delete_selection selected;
        litryn_editor_delete_pass_measurement work;
        allocation_armed = true;
        CHECK(ranges[i](in->f.source, litryn_source_revision(in->f.source), in->f.authored,
                        in->text, in->domain, start, end, &selected, &work) == LITRYN_OK);
        CHECK(selected.outcome == outcome && selected.start == start && selected.end == end &&
              !selected.retained_prefix);
        CHECK(work.bytes_decoded == decoded && work.scalars_emitted == original_scalars);
        if (i == 0)
            first = work;
        else
            same_pass(first, work, i == 1);
        if (i >= 2)
            CHECK(work.boundary_calls == original_scalars - 1);
        if (outcome == LITRYN_EDITOR_DELETE_SELECTED)
        {
            /* Pass only the authentic range result to its matching survivor implementation. */
            CHECK(survivors[i](in->f.source, litryn_source_revision(in->f.source), in->f.authored,
                               in->text, in->domain, selected, &selected, &work) == LITRYN_OK);
            CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED && selected.start == start &&
                  selected.end == end && selected.retained_prefix == retained);
            CHECK(work.bytes_decoded == decoded && work.scalars_emitted == surviving_scalars);
            if (i == 0)
                first_survivor = work;
            else
                same_pass(first_survivor, work, i == 1);
            if (i >= 2)
                CHECK(work.boundary_calls == surviving_scalars - 1);
        }
        allocation_armed = false;
        CHECK(forbidden_allocations == 0);
    }
}

/* Hand-authored logical scalars and source representatives, independent of
 * either generated stream. Compare projection output before using it in queries. */
static void projected_layout(const scan_input *in, const oracle_scalar *want, size_t count)
{
    size_t n = 0;
    const litryn_authored_profile_projection *p = in->domain.projection;
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(p); ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        CHECK(litryn_authored_profile_projection_event(p, i, &event) == LITRYN_OK);
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
            continue;
        CHECK(litryn_authored_profile_projection_fragment(p, i, &fragment) == LITRYN_OK);
        size_t at = fragment.origin.start + event.suppressed_prefix;
        const size_t end = fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
        while (at < end)
        {
            utf8proc_int32_t scalar = (utf8proc_int32_t)fragment.value;
            size_t next = end;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char bytes[4];
                size_t length = end - at < sizeof(bytes) ? end - at : sizeof(bytes);
                CHECK(litryn_source_copy(in->f.source, 1, at, length, bytes) == LITRYN_OK);
                utf8proc_ssize_t width = utf8proc_iterate(bytes, (utf8proc_ssize_t)length, &scalar);
                CHECK(width > 0);
                next = at + (size_t)width;
            }
            else if (fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                     fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
                scalar = ' ';
            CHECK(n < count && scalar == want[n].value && at - event.line_prefix == want[n].start &&
                  next + (next == end ? event.ordinary_extension : 0) == want[n].end);
            ++n;
            at = next;
        }
    }
    CHECK(n == count);
}

/* Independent mutation expectations for paired source representatives. These
 * are content extents, not the intervening formatting syntax. */
static void deletion_representatives(void)
{
    const struct
    {
        const char *source;
        size_t after, before, left_start, right_end;
    } cases[] = {
        {"Hello \\strong{Litryn}— café λ 😀 *.  \\blankline{}", 20, 21, 19, 24},
        {"a\\strong{bc}d", 1, 9, 0, 10},
        {"a\\strong{bc}d", 11, 12, 10, 13},
        {"a\\strong{b}\\emph{c}d", 10, 17, 9, 18},
        {"x\\emph{\\strong{y}}z", 16, 18, 15, 19},
        {"a\\strong{b\\newline{}}d", 20, 21, 10, 22},
        {"a\\strong{\\space{}}b", 17, 18, 9, 19},
    };

    typedef litryn_result (*discover_fn)(
        const litryn_source *, litryn_u64, const litryn_authored_result *, litryn_authored_handle,
        litryn_authored_delete_domain, size_t, bool, litryn_editor_delete_selection *,
        litryn_editor_delete_pass_measurement *);
    const discover_fn functions[] = {litryn_editor_delete_discover, litryn_test_observed_discover,
                                     litryn_test_reference_discover,
                                     litryn_test_full_pair_discover};
    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        scan_input in;
        litryn_authored_profile_projection *owned;
        CHECK(projected_input(&in, cases[c].source, &owned));
        for (size_t rep = 0; rep < 2; ++rep)
            for (size_t back = 0; back < 2; ++back)
                for (size_t f = 0; f < COUNT(functions); ++f)
                {
                    litryn_editor_delete_selection selected;
                    litryn_editor_delete_pass_measurement work;
                    allocation_armed = true;
                    CHECK(functions[f](in.f.source, 1, in.f.authored, in.text, in.domain,
                                       rep ? cases[c].before : cases[c].after, back != 0, &selected,
                                       &work) == LITRYN_OK);
                    allocation_armed = false;
                    CHECK(forbidden_allocations == 0 &&
                          selected.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
                          selected.start == (back ? cases[c].left_start : cases[c].before) &&
                          selected.end == (back ? cases[c].after : cases[c].right_end));
                }
        litryn_authored_profile_projection_destroy(owned);
        fixture_destroy(&in.f);
    }
}

static bool shared_paths(void)
{
    deletion_representatives();
    /* Range deletion retains genuine source atoms, validates the whole suffix. */
    scan_input direct;
    CHECK(input_build(&direct, "a\\space{}\\newline{}bc", 21, 0));
    range_check(&direct, 1, 19, LITRYN_EDITOR_DELETE_SELECTED, 3, 5, 3, true);
    range_check(&direct, 2, 19, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY, 3, 5, 0, false);
    fixture_destroy(&direct.f);

    CHECK(input_build(&direct, "abc\xffz", 5, 0));
    range_check(&direct, 0, 1, LITRYN_EDITOR_DELETE_NONINTERACTIVE, 4, 3, 0, false);
    fixture_destroy(&direct.f);

    const char *sources[] = {("a\\emph{\xcc\x81"
                              "b}c"),
                             "🇦\\strong{🇧}🇨🇩z", "a\\strong{b\\space{}\\newline{}c}d",
                             "x\\emph{\\strong{y}}z"};
    const oracle_scalar combining[] = {{.value = 'a', .start = 0, .end = 1},
                                       {.value = 0x301, .start = 7, .end = 9},
                                       {.value = 'b', .start = 9, .end = 10},
                                       {.value = 'c', .start = 11, .end = 12}};
    const oracle_scalar regional[] = {{.value = 0x1f1e6, .start = 0, .end = 4},
                                      {.value = 0x1f1e7, .start = 12, .end = 16},
                                      {.value = 0x1f1e8, .start = 17, .end = 21},
                                      {.value = 0x1f1e9, .start = 21, .end = 25},
                                      {.value = 'z', .start = 25, .end = 26}};
    const oracle_scalar atoms[] = {
        {.value = 'a', .start = 0, .end = 1},   {.value = 'b', .start = 9, .end = 10},
        {.value = ' ', .start = 10, .end = 18}, {.value = '\n', .start = 18, .end = 28},
        {.value = 'c', .start = 28, .end = 29}, {.value = 'd', .start = 30, .end = 31}};
    const oracle_scalar nested[] = {{.value = 'x', .start = 0, .end = 1},
                                    {.value = 'y', .start = 15, .end = 16},
                                    {.value = 'z', .start = 18, .end = 19}};
    const oracle_scalar *layouts[] = {combining, regional, atoms, nested};
    const size_t counts[] = {4, 5, 6, 3};
    const size_t decoded[] = {5, 17, 4, 3};
    /* Complete outward correction checks use exactly the same whole domain. */
    for (size_t c = 0; c < COUNT(sources); ++c)
    {
        scan_input in;
        litryn_authored_profile_projection *owned;
        CHECK(projected_input(&in, sources[c], &owned));
        projected_layout(&in, layouts[c], counts[c]);
        const size_t start = layouts[c][0].start;
        const size_t end = layouts[c][counts[c] - 1].end;
        typedef litryn_result (*range_boundary_fn)(
            const litryn_source *, litryn_u64, const litryn_authored_profile_projection *, size_t,
            size_t, size_t, size_t, bool *, litryn_editor_delete_pass_measurement *);
        const range_boundary_fn formats[] = {litryn_editor_boundary_validate_range,
                                             litryn_test_observed_boundary_validate_range,
                                             litryn_test_reference_boundary_validate_range,
                                             litryn_test_full_pair_boundary_validate_range};
        const size_t valid_start[] = {9, 17, 10, 15};
        const size_t valid_end[] = {10, 25, 28, 16};
        for (size_t f = 0; f < COUNT(formats); ++f)
        {
            bool valid = false;
            litryn_editor_delete_pass_measurement work;
            allocation_armed = true;
            CHECK(formats[f](in.f.source, 1, owned, start, end, valid_start[c], valid_end[c],
                             &valid, &work) == LITRYN_OK);
            allocation_armed = false;
            CHECK(valid && forbidden_allocations == 0 && work.bytes_decoded == decoded[c] &&
                  work.scalars_emitted == counts[c] && work.boundary_calls == counts[c] - 1);
            if (c < 2)
            {
                CHECK(formats[f](in.f.source, 1, owned, start, end, c ? 12 : 7, c ? 16 : 10, &valid,
                                 &work) == LITRYN_OK &&
                      !valid && work.boundary_calls == counts[c] - 1);
            }
        }

        litryn_editor_delete_selection edge = {.outcome = LITRYN_EDITOR_DELETE_EDGE};
        CHECK(compare_at(&in, start, true, &edge));
        CHECK(compare_at(&in, end, false, &edge));
        navigation_check(&in, start, true, false, LITRYN_EDITOR_BOUNDARY_EDGE, 0, decoded[c],
                         counts[c]);
        navigation_check(&in, end, false, false, LITRYN_EDITOR_BOUNDARY_EDGE, 0, decoded[c],
                         counts[c]);
        if (c == 0)
        {
            navigation_check(&in, 0, false, false, LITRYN_EDITOR_BOUNDARY_FOUND, 9, 5, 4);
            navigation_check(&in, 9, true, false, LITRYN_EDITOR_BOUNDARY_FOUND, 0, 5, 4);
            navigation_check(&in, 9, false, false, LITRYN_EDITOR_BOUNDARY_FOUND, 10, 5, 4);
            navigation_check(&in, 12, true, false, LITRYN_EDITOR_BOUNDARY_FOUND, 11, 5, 4);
            navigation_check(&in, 10, true, true, LITRYN_EDITOR_BOUNDARY_FOUND, 11, 5, 4);
            navigation_check(&in, 11, false, true, LITRYN_EDITOR_BOUNDARY_FOUND, 10, 5, 4);
            navigation_check(&in, 7, false, true, LITRYN_EDITOR_BOUNDARY_UNSUPPORTED, 0, 5, 4);
            range_check(&in, 9, 10, LITRYN_EDITOR_DELETE_SELECTED, 5, 4, 3, true);
            range_check(&in, 7, 10, LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY, 5, 4, 0, false);
            /* Delete before the base of a grapheme whose mark opens a wrapper selects the whole
             * grapheme, into the wrapper, as the session deletes it
             * (test_editor_session_inline.c grapheme_across_wrapper). */
            litryn_editor_delete_selection forward;
            litryn_editor_delete_measurement forward_work;
            CHECK(invoke(litryn_editor_delete_select, &in, 0, false, &forward, &forward_work) ==
                  LITRYN_OK);
            CHECK(compare_at(&in, 0, false, NULL));
            CHECK(forward.outcome == LITRYN_EDITOR_DELETE_SELECTED && forward.start == 0 &&
                  forward.end == 9);
            CHECK(litryn_source_revision(in.f.source) == 1);
        }
        else if (c == 1)
        {
            navigation_check(&in, 0, false, false, LITRYN_EDITOR_BOUNDARY_FOUND, 16, 17, 5);
            navigation_check(&in, 17, true, false, LITRYN_EDITOR_BOUNDARY_FOUND, 0, 17, 5);
            navigation_check(&in, 17, false, false, LITRYN_EDITOR_BOUNDARY_FOUND, 25, 17, 5);
            navigation_check(&in, 25, true, false, LITRYN_EDITOR_BOUNDARY_FOUND, 17, 17, 5);
            navigation_check(&in, 12, true, true, LITRYN_EDITOR_BOUNDARY_UNSUPPORTED, 0, 17, 5);
        }
        else if (c == 2)
        {
            navigation_check(&in, 10, false, false, LITRYN_EDITOR_BOUNDARY_FOUND, 18, 4, 6);
            navigation_check(&in, 28, true, false, LITRYN_EDITOR_BOUNDARY_FOUND, 18, 4, 6);
            range_check(&in, 10, 28, LITRYN_EDITOR_DELETE_SELECTED, 4, 6, 4, true);
            const litryn_editor_delete_selection want = {LITRYN_EDITOR_DELETE_SELECTED, 18, 28,
                                                         true};
            CHECK(compare_at(&in, 18, false, &want));
        }
        litryn_authored_profile_projection_destroy(owned);
        fixture_destroy(&in.f);
    }
    scan_input invalid;
    litryn_authored_profile_projection *invalid_projection;
    CHECK(projected_input(&invalid, "a\\emph{bc\xffz}", &invalid_projection));
    const litryn_editor_delete_selection rejected = {.outcome =
                                                         LITRYN_EDITOR_DELETE_NONINTERACTIVE};
    CHECK(compare_at(&invalid, 0, true, &rejected));
    CHECK(compare_at(&invalid, 11, false, &rejected));
    range_check(&invalid, 7, 8, LITRYN_EDITOR_DELETE_NONINTERACTIVE, 4, 3, 0, false);
    navigation_check(&invalid, 0, false, false, LITRYN_EDITOR_BOUNDARY_UNSUPPORTED, 0, 4, 3);
    navigation_check(&invalid, 11, true, false, LITRYN_EDITOR_BOUNDARY_UNSUPPORTED, 0, 4, 3);
    navigation_check(&invalid, 0, false, true, LITRYN_EDITOR_BOUNDARY_UNSUPPORTED, 0, 4, 3);
    /* Both formatting endpoints precede the invalid bytes in another Text.
     * Finding them does not authorize stopping whole-Paragraph validation. */
    typedef litryn_result (*format_validation_fn)(
        const litryn_source *, litryn_u64, const litryn_authored_profile_projection *, size_t,
        size_t, size_t, size_t, bool *, litryn_editor_delete_pass_measurement *);
    const format_validation_fn formatting[] = {litryn_editor_boundary_validate_range,
                                               litryn_test_observed_boundary_validate_range,
                                               litryn_test_reference_boundary_validate_range,
                                               litryn_test_full_pair_boundary_validate_range};
    for (size_t f = 0; f < COUNT(formatting); ++f)
    {
        bool valid = true;
        litryn_editor_delete_pass_measurement work;
        CHECK(formatting[f](invalid.f.source, 1, invalid_projection, 0, 11, 0, 1, &valid, &work) ==
                  LITRYN_OK &&
              !valid && work.bytes_decoded == 4 && work.scalars_emitted == 3);
    }
    litryn_authored_profile_projection_destroy(invalid_projection);
    fixture_destroy(&invalid.f);
    printf("{\"test\":\"shared_paths\",\"projections\":4,\"allocation_calls_in_stream\":0}\n");
    return true;
}

static bool projected_control(const char *name)
{
    const bool suffix = strcmp(name, "navigation-suffix") == 0;
    scan_input in;
    litryn_authored_profile_projection *owned;
    CHECK(projected_input(&in,
                          suffix ? "a\\emph{bc\xffz}"
                                 : "a\\emph{\xcc\x81"
                                   "b}c",
                          &owned));
    litryn_editor_boundary_outcome outcome;
    litryn_editor_delete_pass_measurement work;
    size_t position = 777;
    allocation_armed = true;
    CHECK(litryn_editor_boundary_query(in.f.source, 1, owned,
                                       in.domain.start + in.domain.suppressed_prefix,
                                       in.domain.end - in.domain.suppressed_suffix, 0, false, false,
                                       &outcome, &position, &work) == LITRYN_OK);
    allocation_armed = false;
    litryn_authored_profile_projection_destroy(owned);
    fixture_destroy(&in.f);
    if (suffix)
        CHECK(outcome == LITRYN_EDITOR_BOUNDARY_UNSUPPORTED);
    else
        CHECK(outcome == LITRYN_EDITOR_BOUNDARY_FOUND && position == 9);
    CHECK(forbidden_allocations == 0);
    return true;
}

static bool hand_control(const char *name)
{
    if (strcmp(name, "projected-fragment") == 0 || strcmp(name, "navigation-suffix") == 0)
        return projected_control(name);
    scan_input in;
    const char *bytes = strcmp(name, "suffix") == 0   ? "abc\xffz"
                        : strcmp(name, "seam") == 0   ? "🇦🇧 🇨"
                        : strcmp(name, "merged") == 0 ? "🇦 🇧"
                                                      : "a\\*\xcc\x81z";
    CHECK(input_build(&in, bytes, strlen(bytes), 0));
    litryn_editor_delete_selection selected;
    litryn_editor_delete_measurement m;
    const size_t caret = strcmp(name, "merged") == 0   ? 4
                         : strcmp(name, "seam") == 0   ? 8
                         : strcmp(name, "suffix") == 0 ? 0
                                                       : 1;
    CHECK(invoke(litryn_editor_delete_select, &in, caret, false, &selected, &m) == LITRYN_OK);
    fixture_destroy(&in.f);
    if (strcmp(name, "suffix") == 0)
    {
        CHECK(selected.outcome == LITRYN_EDITOR_DELETE_NONINTERACTIVE);
    }
    else if (strcmp(name, "merged") == 0)
    {
        CHECK(selected.outcome == LITRYN_EDITOR_DELETE_MERGED_SEAM);
    }
    else if (strcmp(name, "seam") == 0)
    {
        CHECK(selected.outcome == LITRYN_EDITOR_DELETE_SELECTED);
    }
    else
    {
        CHECK(selected.start == 1 && selected.end == 5);
    }
    return true;
}

static double seconds(void)
{
    struct timespec t;
    if (timespec_get(&t, TIME_UTC) != TIME_UTC)
    {
        abort();
    }
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static bool measure(const char *family, const void *bytes, size_t length, size_t split)
{
    scan_input in;
    CHECK(input_build(&in, bytes, length, split));
    oracle_scalar *v;
    size_t n;
    CHECK(collect(&in, &v, &n));
    n = normalize_breaks(v, n);
    segment(v, n);
    const size_t positions[] = {n > 2 ? 1 : 0, n / 2, n > 2 ? n - 1 : n, 0, n};
    for (size_t p = 0; p < COUNT(positions); ++p)
    {
        size_t at = positions[p];
        while (at < n && !v[at].boundary)
        {
            ++at;
        }
        const size_t caret = at == n ? in.domain.end - in.domain.suppressed_suffix : v[at].start;
        for (size_t dir = 0; dir < 2; ++dir)
        {
            const litryn_editor_delete_selection want = expected(v, n, at, dir != 0);
            CHECK(compare_at(&in, caret, dir != 0, &want));
            CHECK(check_calls(&in, v, n, caret, dir != 0, want));
            for (size_t mode = 0; mode < 4; ++mode)
            {
                scan_fn fn = mode == 0   ? litryn_test_full_pair_select
                             : mode == 1 ? litryn_test_reference_select
                             : mode == 2 ? litryn_test_observed_select
                                         : litryn_editor_delete_select;
                for (size_t sample = 0; sample < 9; ++sample)
                {
                    litryn_editor_delete_selection selected;
                    litryn_editor_delete_measurement m;
                    litryn_test_observed_traversed = litryn_test_reference_traversed = 0;
                    litryn_test_observed_decoded_scalars = litryn_test_reference_decoded_scalars =
                        0;
                    const size_t repeats = sample == 0     ? 1
                                           : length < 256  ? 1000
                                           : length < 8192 ? 32
                                                           : 1;
                    const double begin = seconds();
                    for (size_t r = 0; r < repeats; ++r)
                    {
                        CHECK(invoke(fn, &in, caret, dir != 0, &selected, &m) == LITRYN_OK);
                    }
                    const double elapsed_ms = (seconds() - begin) * 1000.0 / (double)repeats;
                    CHECK(same(selected, want));
                    const size_t physical = mode == 1 ? litryn_test_reference_traversed
                                                      : litryn_test_observed_traversed;
                    printf(
                        "{\"family\":\"%s\",\"bytes\":%zu,\"position\":%zu,\"backward\":%s,"
                        "\"mode\":%zu,\"sample\":%zu,\"traversal_observed\":%s,\"ms\":%.9f,"
                        "\"outcome\":%d,\"traversed\":%zu,"
                        "\"decoded\":%zu,\"decoded_scalars\":%zu,\"old_scalars\":%zu,\"survivor_"
                        "scalars\":%zu,\"old_calls\":%zu,\"survivor_calls\":%zu,"
                        "\"spans\":%zu,\"fragments\":%zu,\"state_bytes\":%zu,\"allocations\":%zu,"
                        "\"copies\":%zu}\n",
                        family, length, p, dir ? "true" : "false", mode, sample,
                        mode == 1 || mode == 2 ? "true" : "false", elapsed_ms,
                        (int)selected.outcome, physical / repeats,
                        m.original.bytes_decoded + m.surviving.bytes_decoded,
                        (mode == 1 ? litryn_test_reference_decoded_scalars
                                   : litryn_test_observed_decoded_scalars) /
                            repeats,
                        m.original.scalars_emitted, m.surviving.scalars_emitted,
                        m.original.boundary_calls, m.surviving.boundary_calls,
                        m.original.spans_visited + m.surviving.spans_visited,
                        m.original.fragments_visited + m.surviving.fragments_visited, m.state_bytes,
                        forbidden_allocations, m.text_buffer_bytes_copied);
                }
            }
        }
    }
    free(v);
    fixture_destroy(&in.f);
    return true;
}

static bool benchmark(void)
{
    const char *small = "Dansk æøå Ελληνικά 中文 a\xcc\x81 👩🏽‍💻 z";
    CHECK(measure("small", small, strlen(small), 0));
    const size_t sizes[] = {4096, 16384, 131072, 1048576};
    for (size_t i = 0; i < COUNT(sizes); ++i)
    {
        for (size_t family = 0; family < 3; ++family)
        {
            const char *unit = family == 0 ? "a" : family == 1 ? "aéλ€😀" : "a b!? ";
            const size_t u = strlen(unit);
            const size_t n = sizes[i] / u * u;
            char *bytes = malloc(n);
            CHECK(bytes != NULL);
            for (size_t j = 0; j < n; j += u)
            {
                memcpy(bytes + j, unit, u);
            }
            CHECK(measure(family == 0   ? "ascii"
                          : family == 1 ? "mixed"
                                        : "punctuation",
                          bytes, n, 0));
            if (i == 0 && family == 1)
            {
                CHECK(measure("fragmented", bytes, n, n / 2 + 1));
            }
            free(bytes);
        }
    }
    const size_t n = 65536;
    char *long_text = malloc(2 * n + 3);
    CHECK(long_text != NULL);
    long_text[0] = 'a';
    for (size_t i = 0; i < n; ++i)
    {
        long_text[2 * i + 1] = (char)0xcc;
        long_text[2 * i + 2] = (char)0x81;
    }
    long_text[2 * n + 1] = 'z';
    long_text[2 * n + 2] = 'q';
    CHECK(measure("long_extend", long_text, 2 * n + 3, 0));
    free(long_text);
    const char *contexts[] = {"🇦", "क्"};
    for (size_t c = 0; c < COUNT(contexts); ++c)
    {
        const size_t width = strlen(contexts[c]);
        const size_t count = 8192;
        char *text = malloc(width * count + 1);
        CHECK(text != NULL);
        for (size_t i = 0; i < count; ++i)
        {
            memcpy(text + i * width, contexts[c], width);
        }
        text[width * count] = 'z';
        CHECK(measure(c == 0 ? "long_ri" : "long_indic", text, width * count + 1, 0));
        free(text);
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--bench") == 0)
    {
        return benchmark() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 3 && strcmp(argv[1], "--control") == 0)
    {
        return hand_control(argv[2]) ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--smoke") == 0)
        return correctness() && shared_paths() ? EXIT_SUCCESS : EXIT_FAILURE;
    return correctness() && shared_paths() && projected_control("projected-fragment") &&
                   projected_control("navigation-suffix") && official() && hand_control("merged") &&
                   hand_control("seam") && hand_control("atom") && hand_control("suffix")
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}
