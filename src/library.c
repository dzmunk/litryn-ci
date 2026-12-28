#include "library.h"
#include "authored_lower.h"
#include "authored_value.h"
#include "document_config.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "problem_text.h"
#include "quantity.h"
#include "resource_digest.h"
#include <stdio.h>
#include <string.h>

struct litryn_library_module
{
    litryn_allocator allocator;
    size_t references;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_publishing *graph;
    litryn_command_manifest *manifest;
    litryn_library_style *styles;
    size_t style_count;
    litryn_vector text; /* Typed String values; reserved up front so pointers stay valid. */
    litryn_authored_handle setup;
    bool artworks; /* It declares an `\\artwork`, which composes into a document using it. */
    litryn_source_id id;
    unsigned char digest[32];
    litryn_library_problem problem;
};

typedef struct bank_entry
{
    char *path; /* Its own, freed with it. */
    litryn_library_module *module;
} bank_entry;

typedef struct bank_asset
{
    char *path; /* Its own, freed with it. */
    unsigned char digest[32];
    unsigned char *bytes;
    size_t length;
    litryn_publishing_hint refusal;
    uint32_t
        *outline; /* Two per row of outline_rows; NULL none (litryn_library_bank_supply_outline). */
    size_t outline_rows;
} bank_asset;

struct litryn_library_bank
{
    litryn_allocator allocator;
    bank_entry *entries; /* As many as supplied (DEVELOPMENT "No artificial limits": no table). */
    size_t count, capacity;
    bank_asset *assets;
    size_t asset_count, asset_capacity, asset_bytes;
    litryn_u64 generation;
};

static void drop_outline(litryn_library_bank *b, bank_asset *a)
{
    if (a->outline)
    {
        litryn_deallocate(b->allocator, a->outline, a->outline_rows * 2 * sizeof(uint32_t),
                          _Alignof(uint32_t));
    }
    a->outline = NULL;
    a->outline_rows = 0;
}

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* An entry's own copy of its path, whole: removing the entry frees it, so a file supplied and
 * removed (a refused commit) leaves the bank as it was. */
static litryn_result own_path(const litryn_library_bank *b, const char *path, char **out)
{
    const size_t length = strlen(path);
    if (length == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *copy = NULL;
    TRY(litryn_allocate(b->allocator, length + 1, 1, (void **)&copy));
    memcpy(copy, path, length + 1);
    *out = copy;
    return LITRYN_OK;
}

static void drop_path(const litryn_library_bank *b, char *path)
{
    if (path)
    {
        litryn_deallocate(b->allocator, path, strlen(path) + 1, 1);
    }
}

static litryn_result problem(litryn_library_module *m, litryn_library_outcome outcome, size_t start,
                             size_t length, const char *message)
{
    m->problem = (litryn_library_problem){
        .outcome = outcome, .start = start, .length = length, .message = message};
    return LITRYN_OK;
}

/* The closed library admission, before any graph is built. */
static litryn_result admit_declarations(litryn_library_module *m)
{
    static const char admitted[] =
        "a library admits only \\style, \\let, \\command, \\artwork, one \\lua of helpers "
        "and \\font; prose, pages, paginates, stories and frames outside an artwork belong to a "
        "document";
    litryn_authored_configuration_info configuration;
    const litryn_authored_handle document = litryn_authored_result_root(m->authored);
    TRY(litryn_authored_result_configuration(m->authored, document, &configuration));
    if (configuration.declaration_count)
    {
        litryn_authored_reference reference;
        litryn_authored_origin origin = {0};
        if (litryn_authored_result_reference(m->authored, document, 1, &reference) == LITRYN_OK)
        {
            TRY(litryn_authored_result_whole(m->authored, reference.target, &origin));
        }
        return problem(m, LITRYN_LIBRARY_ADMISSION, origin.start, origin.length,
                       "a library has no \\document; the document that uses it configures itself");
    }
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(m->authored, &root));
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(m->authored, root, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info n;
        TRY(litryn_authored_result_child(m->authored, root, i, &child));
        TRY(litryn_authored_result_node(m->authored, child, &n));
        if (n.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        litryn_authored_origin origin;
        TRY(litryn_authored_result_whole(m->authored, child, &origin));
        if (n.kind == LITRYN_AUTHORED_LUA)
        {
            if (litryn_authored_handle_is_valid(m->setup))
            {
                return problem(m, LITRYN_LIBRARY_ADMISSION, origin.start, origin.length,
                               "a library has at most one \\lua setup");
            }
            m->setup = child;
            continue;
        }
        bool allowed = false;
        if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            size_t segments;
            TRY(litryn_authored_result_construct(m->authored, child, &construct));
            TRY(litryn_authored_result_name_segment_count(m->authored, construct.name, &segments));
            if (segments == 1)
            {
                litryn_authored_origin spelled;
                char name[32] = {0};
                TRY(litryn_authored_result_name_segment(m->authored, construct.name, 0, &spelled));
                if (spelled.length < sizeof(name))
                {
                    TRY(litryn_authored_result_copy_origin(m->authored, &spelled, m->id, m->source,
                                                           name));
                }
                allowed = !strcmp(name, "style") || !strcmp(name, "let") ||
                          !strcmp(name, "command") || !strcmp(name, "font") ||
                          !strcmp(name, "artwork");
                m->artworks = m->artworks || !strcmp(name, "artwork");
                if (!strcmp(name, "use"))
                {
                    return problem(m, LITRYN_LIBRARY_ADMISSION, origin.start, origin.length,
                                   "a library cannot use another library: dependencies have depth "
                                   "one and the document declares them");
                }
            }
        }
        if (!allowed)
        {
            return problem(m, LITRYN_LIBRARY_ADMISSION, origin.start, origin.length, admitted);
        }
    }
    return LITRYN_OK;
}

static litryn_result invalid_value(litryn_library_module *m, litryn_authored_handle value)
{
    litryn_authored_origin origin = {0};
    TRY(litryn_authored_result_whole(m->authored, value, &origin));
    return problem(m, LITRYN_LIBRARY_DECLARATION, origin.start, origin.length,
                   "a library style's value must be one its property takes, in the library's "
                   "own names");
}

static litryn_result read_text(litryn_library_module *m, litryn_authored_handle value,
                               litryn_content_property *p, litryn_flow_budget *budget, bool *valid)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(m->authored, value, &n));
    const size_t start = m->text.length;
    *valid = false;
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL)
    {
        size_t copied = 0;
        TRY(litryn_authored_decode_string(m->source, m->id, m->authored, value, budget, &m->text,
                                          &copied, valid));
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL && p->kind == LITRYN_PRESENTATION_LANGUAGE)
    {
        litryn_authored_name symbol;
        size_t segments;
        TRY(litryn_authored_result_name(m->authored, value, &symbol));
        TRY(litryn_authored_result_name_segment_count(m->authored, symbol, &segments));
        if (segments == 1)
        {
            litryn_authored_origin segment;
            TRY(litryn_authored_result_name_segment(m->authored, symbol, 0, &segment));
            TRY(litryn_authored_result_copy_origin(m->authored, &segment, m->id, m->source,
                                                   (unsigned char *)m->text.data + start));
            m->text.length = start + segment.length;
            *valid = true;
        }
    }
    *valid = *valid && m->text.length != start;
    p->as.text.data = (const unsigned char *)m->text.data + start;
    p->as.text.length = m->text.length - start;
    return LITRYN_OK;
}

/* A `font-family` list: its families in order, kept as typography keeps them
 * (LITRYN_FONT_FAMILY_SEPARATOR). */
static litryn_result read_families(litryn_library_module *m, litryn_authored_handle value,
                                   litryn_content_property *p, litryn_flow_budget *budget,
                                   bool *valid)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(m->authored, value, &n));
    const size_t start = m->text.length;
    *valid = n.entry_count != 0;
    for (size_t i = 0; *valid && i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(m->authored, value, i, &e));
        litryn_authored_node_info name;
        TRY(litryn_authored_result_node(m->authored, e.target, &name));
        if (name.kind != LITRYN_AUTHORED_STRING_LITERAL)
        {
            *valid = false;
            break;
        }
        if (i)
        {
            const unsigned char separator = LITRYN_FONT_FAMILY_SEPARATOR;
            TRY(litryn_vector_append(&m->text, &separator, 1));
        }
        size_t copied = 0;
        TRY(litryn_authored_decode_string(m->source, m->id, m->authored, e.target, budget, &m->text,
                                          &copied, valid));
    }
    *valid = *valid && litryn_presentation_family_list((const unsigned char *)m->text.data + start,
                                                       m->text.length - start, NULL);
    p->as.text.data = (const unsigned char *)m->text.data + start;
    p->as.text.length = m->text.length - start;
    return LITRYN_OK;
}

static litryn_result read_boolean(litryn_library_module *m, litryn_authored_handle value, bool *out,
                                  bool *valid)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(m->authored, value, &n));
    *valid = n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && !n.flags;
    litryn_u32 scalar = 0;
    if (*valid)
    {
        TRY(litryn_authored_result_scalar(m->authored, value, &scalar));
    }
    *out = scalar != 0;
    return LITRYN_OK;
}

/* `italic`: true, false or `toggle` (LANGUAGE §6), a litryn_content_italic. */
static litryn_result read_italic(litryn_library_module *m, litryn_authored_handle value,
                                 unsigned *out, bool *valid)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(m->authored, value, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        bool italic = false;
        TRY(read_boolean(m, value, &italic, valid));
        *out = italic ? LITRYN_CONTENT_ITALIC : LITRYN_CONTENT_UPRIGHT;
        return LITRYN_OK;
    }
    litryn_authored_name symbol;
    size_t segments = 0;
    TRY(litryn_authored_result_name(m->authored, value, &symbol));
    TRY(litryn_authored_result_name_segment_count(m->authored, symbol, &segments));
    *valid = false;
    if (segments == 1)
    {
        litryn_authored_origin word;
        TRY(litryn_authored_result_name_segment(m->authored, symbol, 0, &word));
        char spelled[7];
        if (word.length == 6)
        {
            TRY(litryn_authored_result_copy_origin(m->authored, &word, m->id, m->source, spelled));
            *valid = !memcmp(spelled, "toggle", 6);
        }
    }
    *out = LITRYN_CONTENT_ITALIC_TOGGLE;
    return LITRYN_OK;
}

/* A colour in the library's own names, and what it prints as. */
static litryn_result read_paint(litryn_library_module *m, litryn_authored_handle value,
                                litryn_flow_budget *budget, litryn_u32 *rgb, litryn_ink *ink,
                                bool *valid)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored);
    litryn_color_evaluation col;
    TRY(litryn_color_evaluate(m->allocator, m->source, m->id, m->authored, value, &scope.colors,
                              names, budget, &col));
    *valid = col.outcome == LITRYN_COLOR_EVALUATED;
    if (!*valid)
    {
        return LITRYN_OK;
    }
    *rgb = UINT32_C(0x1000000) | col.rgb; /* COLOR_SET, as typography sets it. */
    *ink = col.ink;
    return LITRYN_OK;
}

/* A gradient in the library's own names (LANGUAGE §5), its stops held in the library's graph's
 * lists, *rgb its first stop's preview. */
static litryn_result read_gradient(litryn_library_module *m, litryn_authored_handle value,
                                   litryn_flow_budget *budget, litryn_library_style *out,
                                   litryn_u32 *rgb, bool *valid)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored);
    litryn_gradient read = {0};
    litryn_color_evaluation col = {0};
    TRY(litryn_gradient_evaluate(m->allocator, m->source, m->id, m->authored, value,
                                 names ? &scope.gradients : NULL, names ? &scope.colors : NULL,
                                 names, budget, litryn_publishing_stop_lists_grown(m->graph), &read,
                                 &col));
    *valid = col.outcome == LITRYN_COLOR_EVALUATED && read.count;
    if (*valid)
    {
        out->gradient = read;
        *rgb = col.rgb;
    }
    return LITRYN_OK;
}

/* `underline`, `overline` or `strike` written as a line (LANGUAGE §5, §6): a paint, a line's
 * name or a record of its paint, width, offset, dash and (not a strike) skip, as typography reads
 * one; `text-stroke` a line of paint, width and join. */
static litryn_result read_text_line(litryn_library_module *m, litryn_authored_handle value,
                                    litryn_library_style *out, litryn_content_property *p,
                                    litryn_flow_budget *budget, bool *valid)
{
    /* An underline's or an overline's `skip` too; a strike is never cut. */
    const unsigned text_line =
        p->kind == LITRYN_PRESENTATION_TEXT_STROKE
            ? LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_JOIN
        : p->kind == LITRYN_PRESENTATION_STRIKE
            ? LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_OFFSET | LITRYN_LINE_DASH
            : LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_OFFSET | LITRYN_LINE_DASH |
                  LITRYN_LINE_SKIP;
    const size_t at = p->kind == LITRYN_PRESENTATION_UNDERLINE  ? 0
                      : p->kind == LITRYN_PRESENTATION_OVERLINE ? 1
                      : p->kind == LITRYN_PRESENTATION_STRIKE   ? 2
                                                                : 3;
    *valid = false;
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored);
    litryn_line_value line = {0};
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(m->allocator, m->source, m->id, m->authored, value, text_line,
                             &scope.lines, names, budget,
                             litryn_publishing_stop_lists_grown(m->graph), &line, &e));
    if ((e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE) ||
        (e.named &&
         ((line.written & ~text_line) || ((line.written & LITRYN_LINE_PAINT) && !line.painted))) ||
        line.gradient.count)
    {
        /* A library's text line keeps one colour: a gradient line is refused as out of range. */
        return LITRYN_OK;
    }
    const litryn_authored_handle paint = e.outcome == LITRYN_LINE_NOT_LINE ? value : e.values[0];
    if (litryn_authored_handle_is_valid(paint))
    {
        litryn_u32 rgb = 0;
        litryn_ink printed = {0};
        TRY(read_paint(m, paint, budget, &rgb, &printed, valid));
        if (!*valid)
        {
            return LITRYN_OK;
        }
        line.written |= LITRYN_LINE_PAINT;
        line.painted = true;
        line.rgb = rgb & UINT32_C(0xffffff);
        line.ink = printed;
    }
    *valid = true;
    out->lines[at] = line;
    out->lined[at] = true;
    p->as.boolean = true;
    return LITRYN_OK;
}

/* The OpenType properties (LANGUAGE §6), `tracking`, `math-font` and the character transforms,
 * as typography reads them: a word (litryn_presentation_choice) or `kerning: none`; a Boolean; a
 * list of set numbers 1 to 20; an em length from -0.1em to 1em; a family name; a transform's
 * quantity. */
static litryn_result read_more(litryn_library_module *m, litryn_authored_handle value,
                               litryn_library_style *out, litryn_content_property *p,
                               litryn_flow_budget *budget, bool *valid)
{
    *valid = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(m->authored, value, &n));
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored);
    switch (p->kind)
    {
        case LITRYN_PRESENTATION_CAPS:
        case LITRYN_PRESENTATION_FIGURES:
        case LITRYN_PRESENTATION_FIGURE_SPACING:
        case LITRYN_PRESENTATION_KERNING:
            if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL &&
                p->kind == LITRYN_PRESENTATION_KERNING)
            {
                litryn_u32 sentinel = 0;
                TRY(litryn_authored_result_scalar(m->authored, value, &sentinel));
                *valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
                p->as.choice = 1; /* `none` */
            }
            else if (n.kind == LITRYN_AUTHORED_SYMBOL)
            {
                litryn_authored_name symbol;
                size_t segments = 0;
                TRY(litryn_authored_result_name(m->authored, value, &symbol));
                TRY(litryn_authored_result_name_segment_count(m->authored, symbol, &segments));
                litryn_authored_origin word;
                char spelled[24];
                if (segments == 1)
                {
                    TRY(litryn_authored_result_name_segment(m->authored, symbol, 0, &word));
                }
                if (segments == 1 && word.length < sizeof(spelled))
                {
                    TRY(litryn_authored_result_copy_origin(m->authored, &word, m->id, m->source,
                                                           spelled));
                    *valid = litryn_presentation_choice(p->kind, (const unsigned char *)spelled,
                                                        word.length, &p->as.choice);
                }
            }
            return LITRYN_OK;
        case LITRYN_PRESENTATION_STYLISTIC_SETS:
            /* [1, 3], or one set alone, 3; [] asks for none. */
            p->as.choice = 0;
            litryn_authored_list sets;
            TRY(litryn_authored_list_read(m->authored, value, &sets));
            *valid = true;
            for (size_t i = 0; *valid && i < sets.count; ++i)
            {
                litryn_authored_handle set = litryn_authored_handle_null();
                TRY(litryn_authored_list_item(m->authored, &sets, i, &set));
                litryn_quantity_evaluation q;
                TRY(litryn_quantity_evaluate_named(m->allocator, m->source, m->id, m->authored, set,
                                                   names, budget, &q));
                const litryn_quantity_rational *r = &q.value.as.scalar;
                *valid = q.outcome == LITRYN_QUANTITY_EVALUATED &&
                         q.value.kind == LITRYN_QUANTITY_SCALAR && !r->negative &&
                         r->denominator == 1 && r->numerator >= 1 && r->numerator <= 20;
                p->as.choice |= *valid ? 1u << (r->numerator - 1) : 0;
            }
            return LITRYN_OK;
        case LITRYN_PRESENTATION_FEATURES:
        {
            /* ["zero", "-calt"] as source's, kept canonical (litryn_presentation_features_sort)
             * in the module's text, which holds as many bytes as its source: each entry's five
             * bytes replace its string's six or more. */
            litryn_authored_list tags;
            TRY(litryn_authored_list_read(m->authored, value, &tags));
            *valid = true;
            const size_t start = m->text.length;
            for (size_t i = 0; *valid && i < tags.count; ++i)
            {
                litryn_authored_entry e = {0};
                TRY(litryn_authored_list_item(m->authored, &tags, i, &e.target));
                litryn_authored_node_info s;
                TRY(litryn_authored_result_node(m->authored, e.target, &s));
                const size_t at = m->text.length;
                size_t copied = 0;
                *valid = s.kind == LITRYN_AUTHORED_STRING_LITERAL;
                if (*valid)
                {
                    TRY(litryn_authored_decode_string(m->source, m->id, m->authored, e.target,
                                                      budget, &m->text, &copied, valid));
                }
                unsigned char entry[LITRYN_PRESENTATION_FEATURE_BYTES];
                *valid =
                    *valid && litryn_presentation_feature((const unsigned char *)m->text.data + at,
                                                          m->text.length - at, entry) ==
                                  LITRYN_PRESENTATION_FEATURE_VALID;
                m->text.length = at;
                if (*valid)
                {
                    TRY(litryn_vector_append(&m->text, entry, sizeof(entry)));
                }
            }
            *valid = *valid && litryn_presentation_features_sort(
                                   (unsigned char *)m->text.data + start, tags.count);
            p->as.text.data = (const unsigned char *)m->text.data + start;
            p->as.text.length = *valid ? m->text.length - start : 0;
            return LITRYN_OK;
        }
        case LITRYN_PRESENTATION_TRACKING:
        {
            litryn_quantity_evaluation q;
            TRY(litryn_quantity_evaluate_named(m->allocator, m->source, m->id, m->authored, value,
                                               names, budget, &q));
            const litryn_quantity_rational em = q.value.as.length.em;
            /* -1/10 <= em <= 1, and no absolute part: an em length of the text's own size. */
            *valid = q.outcome == LITRYN_QUANTITY_EVALUATED &&
                     q.value.kind == LITRYN_QUANTITY_LENGTH &&
                     q.value.as.length.absolute.numerator == 0 &&
                     (em.numerator == 0 || (em.negative ? em.numerator <= UINT64_MAX / 10 &&
                                                              em.numerator * 10 <= em.denominator
                                                        : em.numerator <= em.denominator));
            p->as.size = q.value;
            return LITRYN_OK;
        }
        case LITRYN_PRESENTATION_BASELINE_SHIFT:
        case LITRYN_PRESENTATION_HORIZONTAL_SCALE:
        case LITRYN_PRESENTATION_VERTICAL_SCALE:
        case LITRYN_PRESENTATION_SLANT:
        case LITRYN_PRESENTATION_FONT_WIDTH:
        {
            /* A character transform or font width, as source's (litryn_content_transform_valid). */
            litryn_quantity_evaluation q;
            TRY(litryn_quantity_evaluate_named(m->allocator, m->source, m->id, m->authored, value,
                                               names, budget, &q));
            *valid = q.outcome == LITRYN_QUANTITY_EVALUATED &&
                     litryn_content_transform_valid(p->kind, q.value);
            p->as.size = q.value;
            return LITRYN_OK;
        }
        case LITRYN_PRESENTATION_MATH_FONT:
            return n.kind == LITRYN_AUTHORED_STRING_LITERAL ? read_text(m, value, p, budget, valid)
                                                            : LITRYN_OK;
        case LITRYN_PRESENTATION_STRIKE:
            if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL)
            {
                return read_boolean(m, value, &p->as.boolean, valid);
            }
            return read_text_line(m, value, out, p, budget, valid);
        case LITRYN_PRESENTATION_TEXT_STROKE:
            if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
            {
                /* `none`: no stroke, over any the text inherits. */
                litryn_u32 sentinel = 0;
                TRY(litryn_authored_result_scalar(m->authored, value, &sentinel));
                *valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
                p->as.boolean = false;
                return LITRYN_OK;
            }
            return n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL
                       ? LITRYN_OK
                       : read_text_line(m, value, out, p, budget, valid);
        case LITRYN_PRESENTATION_OVERPRINT:
            /* `none`, `fill`, `stroke` or `both` (LANGUAGE §5): choice 0 to 3. */
            if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
            {
                litryn_u32 sentinel = 0;
                TRY(litryn_authored_result_scalar(m->authored, value, &sentinel));
                *valid = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
                p->as.choice = 0;
            }
            else if (n.kind == LITRYN_AUTHORED_SYMBOL)
            {
                static const char *const words[] = {"fill", "stroke", "both"};
                litryn_authored_name symbol;
                size_t segments = 0;
                TRY(litryn_authored_result_name(m->authored, value, &symbol));
                TRY(litryn_authored_result_name_segment_count(m->authored, symbol, &segments));
                litryn_authored_origin word;
                char spelled[8];
                if (segments == 1)
                {
                    TRY(litryn_authored_result_name_segment(m->authored, symbol, 0, &word));
                }
                if (segments == 1 && word.length < sizeof(spelled))
                {
                    TRY(litryn_authored_result_copy_origin(m->authored, &word, m->id, m->source,
                                                           spelled));
                    spelled[word.length] = '\0';
                    for (unsigned k = 0; k < 3 && !*valid; ++k)
                    {
                        *valid = !strcmp(spelled, words[k]);
                        p->as.choice = k + 1;
                    }
                }
            }
            return LITRYN_OK;
        default:
            return read_boolean(m, value, &p->as.boolean, valid);
    }
}

/* Reads one record's values as a document's style is read when reached, except that a
 * refusal is found once, here, in the library's own bytes. */
static litryn_result read_typed(litryn_library_module *m, litryn_authored_handle record,
                                litryn_library_style *out, litryn_flow_budget *budget)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(m->authored, record, &info));
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry field;
        litryn_authored_entry value;
        litryn_authored_name name;
        litryn_authored_origin spelled;
        char key[32] = {0};
        TRY(litryn_authored_result_entry(m->authored, record, i, &field));
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(m->authored, field.target, &binding));
        if (binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue; /* The style's subject. */
        }
        TRY(litryn_authored_result_entry(m->authored, field.target, 0, &value));
        TRY(litryn_authored_result_name(m->authored, field.target, &name));
        TRY(litryn_authored_result_name_segment(m->authored, name, 0, &spelled));
        if (spelled.length >= sizeof(key))
        {
            continue; /* No text property has so long a name; the graph admitted the rest. */
        }
        TRY(litryn_authored_result_copy_origin(m->authored, &spelled, m->id, m->source, key));
        if (litryn_property_class_of((const unsigned char *)key, strlen(key)) ==
            LITRYN_PROPERTY_BOX)
        {
            /* The paragraph box, read where it is used in the library's own names; the library's
             * graph admitted it (style_box), its problems located in these bytes. */
            size_t k = 0;
            while (strcmp(litryn_property_name(LITRYN_PROPERTY_BOX, k), key))
            {
                ++k;
            }
            out->box[k] = value.target;
            out->box_set |= 1u << k;
            continue;
        }
        if (litryn_property_class_of((const unsigned char *)key, strlen(key)) !=
            LITRYN_PROPERTY_TEXT)
        {
            continue; /* A flat style's other classes and `base` are other owners'. */
        }
        if (out->typed_count == LITRYN_PRESENTATION_PROPERTY_COUNT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* The graph admitted unique text properties. */
        }
        litryn_content_property *p = &out->typed[out->typed_count];
        p->kind = litryn_presentation_property_name((const unsigned char *)key, strlen(key));
        litryn_authored_node_info n;
        TRY(litryn_authored_result_node(m->authored, value.target, &n));
        if (p->kind >= LITRYN_PRESENTATION_CAPS)
        {
            bool valid = false;
            TRY(read_more(m, value.target, out, p, budget, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else if (p->kind == LITRYN_PRESENTATION_FAMILY && n.kind == LITRYN_AUTHORED_SEQUENCE)
        {
            bool valid;
            TRY(read_families(m, value.target, p, budget, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else if (p->kind == LITRYN_PRESENTATION_FAMILY || p->kind == LITRYN_PRESENTATION_LANGUAGE)
        {
            bool valid;
            TRY(read_text(m, value.target, p, budget, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else if (p->kind == LITRYN_PRESENTATION_SIZE)
        {
            litryn_quantity_evaluation evaluated;
            litryn_publishing_names scope;
            TRY(litryn_quantity_evaluate_named(
                m->allocator, m->source, m->id, m->authored, value.target,
                litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored),
                budget, &evaluated));
            if (evaluated.outcome != LITRYN_QUANTITY_EVALUATED ||
                evaluated.value.kind != LITRYN_QUANTITY_LENGTH)
            {
                return invalid_value(m, value.target);
            }
            p->as.size = evaluated.value;
        }
        else if (p->kind == LITRYN_PRESENTATION_COLOR)
        {
            /* Any colour or gradient (LANGUAGE §5), the library's own `\let`s among them. */
            bool valid = false;
            TRY(read_paint(m, value.target, budget, &p->as.color, &out->ink, &valid));
            if (!valid)
            {
                litryn_u32 first = 0;
                TRY(read_gradient(m, value.target, budget, out, &first, &valid));
                p->as.color = UINT32_C(0x1000000) | (first & 0xffffffu);
            }
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else if (p->kind == LITRYN_PRESENTATION_STRONG)
        {
            /* `font-weight`: a whole number from 1 to 1000, as source's (LANGUAGE §6). */
            litryn_quantity_evaluation evaluated;
            litryn_publishing_names scope;
            TRY(litryn_quantity_evaluate_named(
                m->allocator, m->source, m->id, m->authored, value.target,
                litryn_publishing_names_init(&scope, m->graph, m->source, m->id, m->authored),
                budget, &evaluated));
            const litryn_quantity_rational *w = &evaluated.value.as.scalar;
            if (evaluated.outcome != LITRYN_QUANTITY_EVALUATED ||
                evaluated.value.kind != LITRYN_QUANTITY_SCALAR || w->negative ||
                w->denominator != 1 || !w->numerator || w->numerator > 1000)
            {
                return invalid_value(m, value.target);
            }
            p->as.choice = (unsigned)w->numerator;
        }
        else if (p->kind == LITRYN_PRESENTATION_EMPHASIS)
        {
            bool valid = false;
            TRY(read_italic(m, value.target, &p->as.choice, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
        {
            /* `underline` and `overline` written as a line (LANGUAGE §5, §6). */
            bool valid = false;
            TRY(read_text_line(m, value.target, out, p, budget, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        else
        {
            bool valid = false;
            TRY(read_boolean(m, value.target, &p->as.boolean, &valid));
            if (!valid)
            {
                return invalid_value(m, value.target);
            }
        }
        ++out->typed_count;
    }
    return LITRYN_OK;
}

static litryn_result read_styles(litryn_library_module *m)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(m->graph, &view));
    if (!view.style_count)
    {
        return LITRYN_OK;
    }
    void *memory = NULL;
    TRY(litryn_allocate(m->allocator, view.style_count * sizeof(*m->styles),
                        _Alignof(litryn_library_style), &memory));
    m->styles = memory;
    memset(m->styles, 0, view.style_count * sizeof(*m->styles));
    m->style_count = view.style_count;
    /* Decoding never lengthens a spelling, so text never moves once reserved. */
    TRY(litryn_vector_reserve(&m->text, litryn_source_length(m->source) + 1));
    for (size_t i = 0; i < view.style_count && m->problem.outcome == LITRYN_LIBRARY_VALID; ++i)
    {
        /* Per declaration, so a library of any number of styles reads (DEVELOPMENT "No artificial
         * limits"). */
        litryn_flow_budget budget = {.max_visits = 262144,
                                     .max_bytes = 4194304,
                                     .max_records = 65536,
                                     .max_depth = 128,
                                     .max_logical = 1048576};
        litryn_library_style *s = &m->styles[i];
        s->module = m;
        s->composition = view.styles[i].composition;
        if (litryn_authored_handle_is_valid(view.styles[i].properties))
        {
            TRY(read_typed(m, view.styles[i].properties, s, &budget));
        }
        if (m->problem.outcome == LITRYN_LIBRARY_VALID &&
            litryn_authored_handle_is_valid(s->composition))
        {
            litryn_composition_resolution resolved;
            TRY(litryn_composition_resolve_scope(m->allocator, m->source, m->id, m->authored,
                                                 &budget, m->graph, SIZE_MAX, view.styles[i].id,
                                                 litryn_authored_handle_null(), &resolved));
            if (resolved.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
            {
                return problem(m, LITRYN_LIBRARY_DECLARATION, resolved.origin.start,
                               resolved.origin.length,
                               "this library style's composition record is refused");
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result frontend(litryn_library_module *m, const void *bytes, size_t length)
{
    TRY(litryn_source_create(m->allocator, bytes, length, &m->source));
    TRY(litryn_token_stream_create(m->allocator, &m->tokens));
    TRY(litryn_syntax_tree_create(m->allocator, &m->syntax));
    const litryn_u64 revision = litryn_source_revision(m->source);
    TRY(litryn_token_stream_lex(m->tokens, m->source, revision));
    TRY(litryn_syntax_tree_parse(m->syntax, m->source, m->tokens, revision));
    if (!length)
    {
        return problem(m, LITRYN_LIBRARY_ADMISSION, 0, 0, "a library file is empty");
    }
    if (litryn_syntax_tree_diagnostic_count(m->syntax))
    {
        litryn_syntax_diagnostic d;
        TRY(litryn_syntax_tree_diagnostic(m->syntax, 0, &d));
        const char *text = litryn_problem_text((unsigned)d.code);
        return problem(m, LITRYN_LIBRARY_SYNTAX, d.start, d.length,
                       text ? text : litryn_syntax_diagnostic_name(d.code));
    }
    TRY(litryn_authored_lower_full(m->allocator, m->source, m->syntax, m->id, &m->authored));
    TRY(admit_declarations(m));
    if (m->problem.outcome != LITRYN_LIBRARY_VALID)
    {
        return LITRYN_OK;
    }
    litryn_publishing_report graph = {0};
    const litryn_result built =
        litryn_publishing_build_module(m->allocator, m->source, m->id, m->authored, &graph);
    TRY(built);
    if (graph.outcome != LITRYN_PUBLISHING_READY)
    {
        /* The graph's own sentence when it has one: the same words a document gets. */
        const char *hinted = litryn_publishing_hint_message(graph.hint);
        const char *said =
            hinted ? hinted : litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_FORM);
        const litryn_authored_origin at = graph.origin;
        litryn_publishing_report_destroy(&graph);
        return problem(m, LITRYN_LIBRARY_DECLARATION, at.start, at.length, said);
    }
    m->graph = graph.result;
    litryn_held_text_destroy(&graph.text);
    litryn_command_manifest_report manifest = {0};
    const litryn_command_limits schema = {.fields = 1024,
                                          .bytes = 1048576,
                                          .visits = 1048576,
                                          .depth = 1024,
                                          .storage_bytes = 4194304};
    TRY(litryn_command_manifest_collect(
        m->allocator, m->source, m->id, m->authored,
        (litryn_command_manifest_limits){.commands = SIZE_MAX, .schema = schema}, &manifest));
    if (manifest.outcome != LITRYN_COMMAND_MANIFEST_VALID)
    {
        return problem(m, LITRYN_LIBRARY_MANIFEST, manifest.origin.start, manifest.origin.length,
                       manifest.message);
    }
    m->manifest = manifest.result;
    return read_styles(m);
}

void litryn_library_fragment_destroy(litryn_library_fragment *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    *f = (litryn_library_fragment){0};
}

litryn_result litryn_library_fragment_parse(litryn_allocator allocator, const void *bytes,
                                            size_t length, litryn_source_id id,
                                            litryn_library_fragment *out)
{
    litryn_library_fragment f = {.allocator = allocator};
    litryn_result r = litryn_source_create(allocator, bytes, length, &f.source);
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(allocator, &f.tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(allocator, &f.syntax);
    }
    const litryn_u64 revision = f.source ? litryn_source_revision(f.source) : 0;
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(f.tokens, f.source, revision);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, revision);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_lower_full(allocator, f.source, f.syntax, id, &f.authored);
    }
    if (r != LITRYN_OK)
    {
        litryn_library_fragment_destroy(&f);
        return r;
    }
    f.valid = litryn_syntax_tree_diagnostic_count(f.syntax) == 0;
    *out = f;
    return LITRYN_OK;
}

static void destroy_module(litryn_library_module *m)
{
    litryn_command_manifest_destroy(m->manifest);
    litryn_publishing_destroy(m->graph);
    if (m->styles)
    {
        litryn_deallocate(m->allocator, m->styles, m->style_count * sizeof(*m->styles),
                          _Alignof(litryn_library_style));
    }
    litryn_vector_destroy(&m->text);
    litryn_authored_result_destroy(m->authored);
    litryn_syntax_tree_destroy(m->syntax);
    litryn_token_stream_destroy(m->tokens);
    litryn_source_destroy(m->source);
    litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_library_module));
}

litryn_result litryn_library_module_create(litryn_allocator allocator, const void *bytes,
                                           size_t length, litryn_library_module **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) || (!bytes && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_library_module *m = NULL;
    TRY(litryn_allocate(allocator, sizeof(*m), _Alignof(litryn_library_module), (void **)&m));
    *m = (litryn_library_module){
        .allocator = allocator, .references = 1, .setup = litryn_authored_handle_null()};
    litryn_result r = litryn_vector_init(&m->text, allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_resource_digest(bytes, length, m->digest);
    }
    if (r == LITRYN_OK)
    {
        litryn_u64 id = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            id = (id << 8) | m->digest[i];
        }
        m->id = (litryn_source_id){id | ((litryn_u64)1 << 63)};
        r = frontend(m, bytes, length);
    }
    if (r == LITRYN_OK && m->problem.outcome != LITRYN_LIBRARY_VALID)
    {
        litryn_library_position(m, m->problem.start, &m->problem.line, &m->problem.column);
    }
    if (r != LITRYN_OK)
    {
        destroy_module(m);
        return r;
    }
    *out = m;
    return LITRYN_OK;
}

void litryn_library_module_retain(litryn_library_module *m)
{
    if (m)
    {
        ++m->references;
    }
}

void litryn_library_module_release(litryn_library_module *m)
{
    if (m && --m->references == 0)
    {
        destroy_module(m);
    }
}

litryn_library_view litryn_library_module_view(const litryn_library_module *m)
{
    litryn_library_view v = {.source = m->source,
                             .syntax = m->syntax,
                             .source_id = m->id,
                             .authored = m->authored,
                             .graph = m->graph,
                             .manifest = m->manifest,
                             .setup = m->setup,
                             .artworks = m->artworks,
                             .style_count = m->style_count,
                             .styles = m->styles,
                             .problem = m->problem};
    memcpy(v.digest, m->digest, sizeof(v.digest));
    return v;
}

static bool project_path_valid(const unsigned char *path, size_t length, const char *suffix)
{
    const size_t n = strlen(suffix);
    if (!path || length <= n || memcmp(path + length - n, suffix, n))
    {
        return false;
    }
    size_t segment = 0;
    for (size_t i = 0; i <= length; ++i)
    {
        if (i == length || path[i] == '/')
        {
            const unsigned char *s = path + i - segment;
            if (!segment || (segment == 1 && s[0] == '.') ||
                (segment == 2 && s[0] == '.' && s[1] == '.'))
            {
                return false;
            }
            segment = 0;
            continue;
        }
        const unsigned char c = path[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
        {
            return false;
        }
        ++segment;
    }
    return true;
}

bool litryn_library_path_valid(const unsigned char *path, size_t length)
{
    return project_path_valid(path, length, ".litryn");
}

bool litryn_resource_path_valid(const unsigned char *path, size_t length)
{
    return project_path_valid(path, length, ".png") || project_path_valid(path, length, ".jpg") ||
           project_path_valid(path, length, ".jpeg") || project_path_valid(path, length, ".tif") ||
           project_path_valid(path, length, ".tiff") || project_path_valid(path, length, ".pdf") ||
           project_path_valid(path, length, ".svg");
}

bool litryn_font_path_valid(const unsigned char *path, size_t length)
{
    return project_path_valid(path, length, ".ttf") || project_path_valid(path, length, ".otf") ||
           project_path_valid(path, length, ".ttc") || project_path_valid(path, length, ".otc");
}

bool litryn_profile_path_valid(const unsigned char *path, size_t length)
{
    return project_path_valid(path, length, ".icc") || project_path_valid(path, length, ".icm");
}

static unsigned font_u16(const unsigned char *at)
{
    return (unsigned)at[0] << 8 | at[1];
}

static size_t font_u32(const unsigned char *at)
{
    return (size_t)at[0] << 24 | (size_t)at[1] << 16 | (size_t)at[2] << 8 | at[3];
}

size_t litryn_font_file_face_count(const unsigned char *bytes, size_t length)
{
    if (!bytes || length < 12)
    {
        return 0;
    }
    if (memcmp(bytes, "ttcf", 4))
    {
        return 1;
    }
    const size_t count = font_u32(bytes + 8);
    return count <= (length - 12) / 4 ? count : 0;
}

/* Where face `index`'s table directory starts, or SIZE_MAX where the file holds no such face or
 * its directory does not lie within the file. A collection's table offsets, like a single face's,
 * count from the file's start. */
static size_t font_face_at(const unsigned char *bytes, size_t length, size_t index)
{
    if (index >= litryn_font_file_face_count(bytes, length))
    {
        return SIZE_MAX;
    }
    const size_t at = memcmp(bytes, "ttcf", 4) ? 0 : font_u32(bytes + 12 + 4 * index);
    return at <= length && length - at >= 12 && font_u16(bytes + at + 4) <= (length - at - 12) / 16
               ? at
               : SIZE_MAX;
}

/* One table of face `index` of a font file, *length bytes at its start, or NULL where the face's
 * directory or the table does not lie within the file. */
static const unsigned char *font_table(const unsigned char *bytes, size_t length, size_t index,
                                       const char tag[4], size_t *table_length)
{
    const size_t at = font_face_at(bytes, length, index);
    if (at == SIZE_MAX)
    {
        return NULL;
    }
    const size_t tables = font_u16(bytes + at + 4);
    for (size_t i = 0; i < tables; ++i)
    {
        const unsigned char *record = bytes + at + 12 + 16 * i;
        const size_t offset = font_u32(record + 8);
        const size_t size = font_u32(record + 12);
        if (!memcmp(record, tag, 4))
        {
            if (offset > length || size > length - offset)
            {
                return NULL;
            }
            *table_length = size;
            return bytes + offset;
        }
    }
    return NULL;
}

bool litryn_font_file_has_table(const unsigned char *bytes, size_t length, size_t index,
                                const char tag[4])
{
    size_t size = 0;
    return font_table(bytes, length, index, tag, &size) != NULL;
}

litryn_font_embedding litryn_font_file_embedding(const unsigned char *bytes, size_t length,
                                                 size_t index)
{
    size_t size = 0;
    const unsigned char *os2 = font_table(bytes, length, index, "OS/2", &size);
    const unsigned type = os2 && size >= 10 ? font_u16(os2 + 8) : 0;
    /* No subsetting or bitmaps only forbid what every output writes: each drawn glyph's outline. */
    if (type & 0x0300u)
    {
        return LITRYN_FONT_EMBEDDING_RESTRICTED;
    }
    return type & 0x0008u   ? LITRYN_FONT_EMBEDDING_EDITABLE
           : type & 0x0004u ? LITRYN_FONT_EMBEDDING_PREVIEW
           : type & 0x0002u ? LITRYN_FONT_EMBEDDING_RESTRICTED
                            : LITRYN_FONT_EMBEDDING_INSTALLABLE;
}

/* A name record's string as UTF-8: UTF-16BE (Windows Unicode) or ASCII (Macintosh Roman, refused
 * past ASCII), into `family` unless it is NULL, its length in *written. False for a control
 * character, an unpaired surrogate or an empty name. */
static bool font_name_text(const unsigned char *text, size_t length, bool wide, char *family,
                           size_t *written)
{
    size_t n = 0;
    for (size_t i = 0; i < length;)
    {
        unsigned long c;
        if (!wide)
        {
            c = text[i++];
            if (c > 0x7f)
            {
                return false;
            }
        }
        else
        {
            if (length - i < 2)
            {
                return false;
            }
            c = font_u16(text + i);
            i += 2;
            if (c >= 0xd800 && c <= 0xdbff)
            {
                const unsigned long low = length - i >= 2 ? font_u16(text + i) : 0;
                if (low < 0xdc00 || low > 0xdfff)
                {
                    return false;
                }
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                i += 2;
            }
            else if (c >= 0xdc00 && c <= 0xdfff)
            {
                return false;
            }
        }
        unsigned char utf8[4];
        size_t bytes = 0;
        if (c < 0x20 || c == 0x7f)
        {
            return false;
        }
        if (c < 0x80)
        {
            utf8[bytes++] = (unsigned char)c;
        }
        else if (c < 0x800)
        {
            utf8[bytes++] = (unsigned char)(0xc0 | c >> 6);
            utf8[bytes++] = (unsigned char)(0x80 | (c & 0x3f));
        }
        else if (c < 0x10000)
        {
            utf8[bytes++] = (unsigned char)(0xe0 | c >> 12);
            utf8[bytes++] = (unsigned char)(0x80 | (c >> 6 & 0x3f));
            utf8[bytes++] = (unsigned char)(0x80 | (c & 0x3f));
        }
        else
        {
            utf8[bytes++] = (unsigned char)(0xf0 | c >> 18);
            utf8[bytes++] = (unsigned char)(0x80 | (c >> 12 & 0x3f));
            utf8[bytes++] = (unsigned char)(0x80 | (c >> 6 & 0x3f));
            utf8[bytes++] = (unsigned char)(0x80 | (c & 0x3f));
        }
        if (family)
        {
            memcpy(family + n, utf8, bytes);
        }
        n += bytes; /* At most twice the record's 65,535 bytes. */
    }
    *written = n;
    return n != 0;
}

void litryn_font_file_family(const litryn_font_file_face *face, char *family)
{
    size_t written = 0;
    if (face->family_length &&
        font_name_text(face->name, face->name_length, face->wide, family, &written))
    {
        family[written] = 0;
        return;
    }
    family[0] = 0;
}

/* The family name: name ID 16, else 1; of each, a Windows Unicode record in US English, then any
 * Windows Unicode one, then a Macintosh Roman one in English. */
static bool font_family(const unsigned char *bytes, size_t length, size_t index,
                        litryn_font_file_face *out)
{
    size_t size = 0;
    const unsigned char *name = font_table(bytes, length, index, "name", &size);
    if (!name || size < 6)
    {
        return false;
    }
    const size_t count = font_u16(name + 2);
    const size_t strings = font_u16(name + 4);
    if (count > (size - 6) / 12 || strings > size)
    {
        return false;
    }
    static const unsigned ids[2] = {16, 1};
    for (size_t id = 0; id < 2; ++id)
    {
        for (int pass = 0; pass < 3; ++pass)
        {
            for (size_t i = 0; i < count; ++i)
            {
                const unsigned char *record = name + 6 + 12 * i;
                const unsigned platform = font_u16(record);
                const unsigned encoding = font_u16(record + 2);
                const unsigned language = font_u16(record + 4);
                const size_t text = strings + font_u16(record + 10);
                const size_t n = font_u16(record + 8);
                const bool windows = platform == 3 && (encoding == 1 || encoding == 10);
                const bool wanted = font_u16(record + 6) == ids[id] &&
                                    (pass == 0   ? windows && language == 0x409
                                     : pass == 1 ? windows
                                                 : platform == 1 && encoding == 0 && language == 0);
                if (wanted && text <= size && n <= size - text &&
                    font_name_text(name + text, n, windows, NULL, &out->family_length))
                {
                    out->name = name + text;
                    out->name_length = n;
                    out->wide = windows;
                    return true;
                }
            }
        }
    }
    return false;
}

/* Whether the face's fvar lists this axis. */
static bool font_axis(const unsigned char *bytes, size_t length, size_t index, const char tag[4])
{
    size_t size = 0;
    const unsigned char *fvar = font_table(bytes, length, index, "fvar", &size);
    if (!fvar || size < 16)
    {
        return false;
    }
    const size_t axes = font_u16(fvar + 4);
    const size_t count = font_u16(fvar + 8);
    const size_t record = font_u16(fvar + 10);
    if (record < 20 || axes > size || count > (size - axes) / record)
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (!memcmp(fvar + axes + i * record, tag, 4))
        {
            return true;
        }
    }
    return false;
}

bool litryn_font_file_describe(const unsigned char *bytes, size_t length, size_t index,
                               litryn_font_file_face *out)
{
    litryn_font_file_face face = {0};
    if (!out || font_face_at(bytes, length, index) == SIZE_MAX ||
        !font_family(bytes, length, index, &face))
    {
        return false;
    }
    size_t size = 0;
    const unsigned char *os2 = font_table(bytes, length, index, "OS/2", &size);
    unsigned weight = 400;
    unsigned width = 5;
    if (os2 && size >= 64)
    {
        weight = font_u16(os2 + 4);
        width = font_u16(os2 + 6);
        face.italic = (font_u16(os2 + 62) & 0x0201u) != 0; /* ITALIC or OBLIQUE. */
    }
    else
    {
        const unsigned char *head = font_table(bytes, length, index, "head", &size);
        face.italic = head && size >= 46 && (font_u16(head + 44) & 2u);
    }
    /* A weight class of 1 to 9 is the old hundreds' digit. */
    weight = weight >= 1 && weight <= 9 ? weight * 100 : weight;
    weight = weight < 100 ? 100 : weight > 900 ? 900 : weight;
    static const unsigned widths[10] = {1000, 500, 625, 750, 875, 1000, 1125, 1250, 1500, 2000};
    face.weight = weight == 400 || font_axis(bytes, length, index, "wght") ? 0 : weight;
    face.width = width > 9 || widths[width] == 1000 || font_axis(bytes, length, index, "wdth")
                     ? 0
                     : widths[width];
    face.embedding = litryn_font_file_embedding(bytes, length, index);
    *out = face;
    return true;
}

/* A direct-root invocation's named argument, or null. */
static litryn_result use_field(const litryn_authored_result *authored, litryn_source_id id,
                               const litryn_source *source, litryn_authored_handle h,
                               const char *field, litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, h, &info));
    *out = litryn_authored_handle_null();
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_name name;
        size_t segments = 0;
        TRY(litryn_authored_result_entry(authored, h, i, &e));
        litryn_authored_node_info target;
        if (field[0] == '*' && i == 0 && e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            litryn_authored_result_node(authored, e.target, &target) == LITRYN_OK &&
            target.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
        {
            /* The subject, written first without its name. */
            litryn_authored_entry value;
            if (litryn_authored_result_entry(authored, e.target, 0, &value) == LITRYN_OK)
            {
                *out = value.target;
            }
            continue;
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            litryn_authored_result_name(authored, e.target, &name) != LITRYN_OK ||
            litryn_authored_result_name_segment_count(authored, name, &segments) != LITRYN_OK ||
            segments != 1)
        {
            continue;
        }
        litryn_authored_origin spelled;
        char key[16] = {0};
        TRY(litryn_authored_result_name_segment(authored, name, 0, &spelled));
        if (spelled.length >= sizeof(key))
        {
            continue;
        }
        TRY(litryn_authored_result_copy_origin(authored, &spelled, id, source, key));
        litryn_authored_entry value;
        if (!strcmp(key, field) &&
            litryn_authored_result_entry(authored, e.target, 0, &value) == LITRYN_OK)
        {
            *out = value.target;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_library_declared_uses(litryn_allocator allocator, const litryn_source *source,
                                           litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           const litryn_library_bank *bank, litryn_vector *out,
                                           litryn_held_text *names)
{
    /* Every \\use, in source order, into the caller's vector of litryn_library_use (no ceiling,
     * DEVELOPMENT "No artificial limits"). */
    TRY(litryn_vector_init(out, allocator, sizeof(litryn_library_use),
                           _Alignof(litryn_library_use)));
    litryn_authored_handle root;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_root_content(authored, &root));
    TRY(litryn_authored_result_node(authored, root, &info));
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info n;
        litryn_authored_construct_info construct;
        size_t segments = 0;
        TRY(litryn_authored_result_child(authored, root, i, &child));
        TRY(litryn_authored_result_node(authored, child, &n));
        if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
            litryn_authored_result_construct(authored, child, &construct) != LITRYN_OK ||
            !construct.has_name ||
            litryn_authored_result_name_segment_count(authored, construct.name, &segments) !=
                LITRYN_OK ||
            segments != 1)
        {
            continue;
        }
        litryn_authored_origin spelled;
        char name[8] = {0};
        TRY(litryn_authored_result_name_segment(authored, construct.name, 0, &spelled));
        if (spelled.length >= sizeof(name))
        {
            continue;
        }
        TRY(litryn_authored_result_copy_origin(authored, &spelled, id, source, name));
        if (strcmp(name, "use"))
        {
            continue;
        }
        litryn_library_use use = {.library = "", .path = "", .status = LITRYN_LIBRARY_USE_PATH};
        TRY(litryn_authored_result_whole(authored, child, &use.whole));
        litryn_authored_handle library;
        litryn_authored_handle path;
        litryn_authored_handle pin;
        TRY(use_field(authored, id, source, child, "*library", &library));
        TRY(use_field(authored, id, source, child, "file", &path));
        TRY(use_field(authored, id, source, child, "sha256", &pin));
        if (litryn_authored_handle_is_valid(library))
        {
            litryn_authored_name symbol;
            size_t parts = 0;
            litryn_authored_origin segment;
            if (litryn_authored_result_name(authored, library, &symbol) == LITRYN_OK &&
                litryn_authored_result_name_segment_count(authored, symbol, &parts) == LITRYN_OK &&
                parts == 1 &&
                litryn_authored_result_name_segment(authored, symbol, 0, &segment) == LITRYN_OK &&
                segment.length)
            {
                char *held = NULL;
                TRY(litryn_held_text_make(names, segment.length, &held));
                TRY(litryn_authored_result_copy_origin(authored, &segment, id, source, held));
                use.library = held;
            }
        }
        use.pinned = litryn_authored_handle_is_valid(pin);
        litryn_vector decoded;
        TRY(litryn_vector_init(&decoded, allocator, 1, 1));
        litryn_flow_budget budget = {
            .max_visits = 4096, .max_bytes = 4096, .max_records = 16, .max_depth = 8};
        bool valid = false;
        size_t copied = 0;
        litryn_result r = LITRYN_OK;
        if (litryn_authored_handle_is_valid(path))
        {
            litryn_authored_node_info value;
            r = litryn_authored_result_node(authored, path, &value);
            if (r == LITRYN_OK && value.kind == LITRYN_AUTHORED_STRING_LITERAL)
            {
                r = litryn_authored_decode_string(source, id, authored, path, &budget, &decoded,
                                                  &copied, &valid);
            }
        }
        if (r == LITRYN_OK && valid && litryn_library_path_valid(decoded.data, decoded.length))
        {
            r = litryn_held_text_hold(names, decoded.data, decoded.length, &use.path);
        }
        if (r == LITRYN_OK && use.path && *use.path)
        {
            use.module = litryn_library_bank_find(bank, use.path);
            use.status = !use.module ? LITRYN_LIBRARY_USE_MISSING
                         : use.module->problem.outcome != LITRYN_LIBRARY_VALID
                             ? LITRYN_LIBRARY_USE_REFUSED
                             : LITRYN_LIBRARY_USE_READY;
        }
        if (r == LITRYN_OK && use.pinned && use.module && use.status == LITRYN_LIBRARY_USE_READY)
        {
            litryn_vector_clear(&decoded);
            valid = false;
            r = litryn_authored_decode_string(source, id, authored, pin, &budget, &decoded, &copied,
                                              &valid);
            char hex[65] = {0};
            for (size_t b = 0; b < 32; ++b)
            {
                static const char digits[] = "0123456789abcdef";
                hex[2 * b] = digits[use.module->digest[b] >> 4];
                hex[2 * b + 1] = digits[use.module->digest[b] & 15];
            }
            if (r == LITRYN_OK && (!valid || decoded.length != 64 || memcmp(decoded.data, hex, 64)))
            {
                use.status = LITRYN_LIBRARY_USE_PIN;
            }
        }
        litryn_vector_destroy(&decoded);
        TRY(r);
        TRY(litryn_vector_append(out, &use, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_library_bank_create(litryn_allocator allocator, litryn_library_bank **out)
{
    if (!out || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_library_bank *b = NULL;
    TRY(litryn_allocate(allocator, sizeof(*b), _Alignof(litryn_library_bank), (void **)&b));
    *b = (litryn_library_bank){.allocator = allocator};
    *out = b;
    return LITRYN_OK;
}

void litryn_library_bank_destroy(litryn_library_bank *b)
{
    if (b)
    {
        for (size_t i = 0; i < b->count; ++i)
        {
            litryn_library_module_release(b->entries[i].module);
            drop_path(b, b->entries[i].path);
        }
        if (b->entries)
        {
            litryn_deallocate(b->allocator, b->entries, b->capacity * sizeof(*b->entries),
                              _Alignof(bank_entry));
        }
        for (size_t i = 0; i < b->asset_count; ++i)
        {
            litryn_deallocate(b->allocator, b->assets[i].bytes, b->assets[i].length, 1);
            drop_outline(b, &b->assets[i]);
            drop_path(b, b->assets[i].path);
        }
        if (b->assets)
        {
            litryn_deallocate(b->allocator, b->assets, b->asset_capacity * sizeof(*b->assets),
                              _Alignof(bank_asset));
        }
        litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(litryn_library_bank));
    }
}

litryn_result litryn_library_bank_supply(litryn_library_bank *b, const char *path,
                                         const void *bytes, size_t length)
{
    if (!b || !path || !litryn_library_path_valid((const unsigned char *)path, strlen(path)) ||
        (!bytes && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t at = 0;
    while (at < b->count && strcmp(b->entries[at].path, path))
    {
        ++at;
    }
    if (at == b->count && b->count == b->capacity)
    {
        const size_t grown = b->capacity ? b->capacity * 2 : 4;
        bank_entry *next = NULL;
        if (b->capacity > SIZE_MAX / 2 / sizeof(*next))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(b->allocator, grown * sizeof(*next), _Alignof(bank_entry),
                            (void **)&next));
        if (b->count)
        {
            memcpy(next, b->entries, b->count * sizeof(*next));
            litryn_deallocate(b->allocator, b->entries, b->capacity * sizeof(*next),
                              _Alignof(bank_entry));
        }
        b->entries = next;
        b->capacity = grown;
    }
    unsigned char digest[32];
    TRY(litryn_resource_digest(bytes, length, digest));
    litryn_library_module *module = NULL;
    for (size_t i = 0; i < b->count && !module; ++i)
    {
        if (!memcmp(b->entries[i].module->digest, digest, sizeof(digest)))
        {
            module = b->entries[i].module;
            litryn_library_module_retain(module);
        }
    }
    if (!module)
    {
        TRY(litryn_library_module_create(b->allocator, bytes, length, &module));
    }
    if (at == b->count)
    {
        char *held = NULL;
        const litryn_result owned = own_path(b, path, &held);
        if (owned != LITRYN_OK)
        {
            litryn_library_module_release(module);
            return owned;
        }
        b->entries[at].path = held;
        b->entries[at].module = module;
        ++b->count;
        ++b->generation;
        return LITRYN_OK;
    }
    if (b->entries[at].module == module)
    {
        litryn_library_module_release(module);
        return LITRYN_OK;
    }
    litryn_library_module_release(b->entries[at].module);
    b->entries[at].module = module;
    ++b->generation;
    return LITRYN_OK;
}

litryn_result litryn_library_bank_stage(const litryn_library_bank *b, const char *path,
                                        const void *bytes, size_t length,
                                        litryn_library_module **out)
{
    if (!b || !path || !out || (!bytes && length) || !litryn_library_bank_find(b, path))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char digest[32];
    TRY(litryn_resource_digest(bytes, length, digest));
    for (size_t i = 0; i < b->count; ++i)
    {
        if (!memcmp(b->entries[i].module->digest, digest, sizeof(digest)))
        {
            litryn_library_module_retain(b->entries[i].module);
            *out = b->entries[i].module;
            return LITRYN_OK;
        }
    }
    return litryn_library_module_create(b->allocator, bytes, length, out);
}

void litryn_library_bank_install(litryn_library_bank *b, const char *path,
                                 litryn_library_module *staged)
{
    for (size_t at = 0; b && staged && at < b->count; ++at)
    {
        if (!strcmp(b->entries[at].path, path))
        {
            if (b->entries[at].module == staged)
            {
                litryn_library_module_release(staged);
                return;
            }
            litryn_library_module_release(b->entries[at].module);
            b->entries[at].module = staged;
            ++b->generation;
            return;
        }
    }
    litryn_library_module_release(staged);
}

/* A staged image keeps the old table until it knows the edit has committed. */
static litryn_result asset_room(litryn_library_bank *b, bool keep)
{
    if (b->asset_count == b->asset_capacity)
    {
        if (b->asset_capacity > SIZE_MAX / 2 / sizeof(*b->assets))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        const size_t capacity = b->asset_capacity ? b->asset_capacity * 2 : 8;
        void *grown = NULL;
        TRY(litryn_allocate(b->allocator, capacity * sizeof(*b->assets), _Alignof(bank_asset),
                            &grown));
        if (b->asset_count)
        {
            memcpy(grown, b->assets, b->asset_count * sizeof(*b->assets));
        }
        if (b->assets && !keep)
        {
            litryn_deallocate(b->allocator, b->assets, b->asset_capacity * sizeof(*b->assets),
                              _Alignof(bank_asset));
        }
        b->assets = grown;
        b->asset_capacity = capacity;
    }
    return LITRYN_OK;
}

litryn_result litryn_library_bank_supply_asset(litryn_library_bank *b, const char *path,
                                               const void *bytes, size_t length)
{
    return litryn_library_bank_hold_asset(b, path, bytes, length, LITRYN_PUBLISHING_HINT_NONE);
}

litryn_result litryn_library_bank_hold_asset(litryn_library_bank *b, const char *path,
                                             const void *bytes, size_t length,
                                             litryn_publishing_hint refusal)
{
    if (!b || !path || !bytes || !length ||
        !(litryn_resource_path_valid((const unsigned char *)path, strlen(path)) ||
          litryn_font_path_valid((const unsigned char *)path, strlen(path)) ||
          litryn_profile_path_valid((const unsigned char *)path, strlen(path))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char digest[32];
    TRY(litryn_resource_digest(bytes, length, digest));
    size_t at = 0;
    while (at < b->asset_count && strcmp(b->assets[at].path, path))
    {
        ++at;
    }
    const bool replacing = at < b->asset_count;
    if (replacing && !memcmp(b->assets[at].digest, digest, sizeof(digest)) &&
        b->assets[at].refusal == refusal)
    {
        return LITRYN_OK;
    }
    const size_t held = replacing ? b->assets[at].length : 0;
    /* No asset count or byte ceiling (DEVELOPMENT "No artificial limits"): the total must only not
     * wrap. */
    if (b->generation == UINT64_MAX || length > SIZE_MAX - (b->asset_bytes - held))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (!replacing)
    {
        TRY(asset_room(b, false));
    }
    char *named = NULL;
    if (!replacing)
    {
        TRY(own_path(b, path, &named));
    }
    void *copy = NULL;
    const litryn_result copied = litryn_allocate(b->allocator, length, 1, &copy);
    if (copied != LITRYN_OK)
    {
        drop_path(b, named);
        return copied;
    }
    memcpy(copy, bytes, length);
    if (replacing)
    {
        litryn_deallocate(b->allocator, b->assets[at].bytes, b->assets[at].length, 1);
        drop_outline(b, &b->assets[at]); /* Other bytes: their own outline, when supplied. */
    }
    else
    {
        b->assets[at].path = named;
        b->assets[at].outline = NULL;
        b->assets[at].outline_rows = 0;
        ++b->asset_count;
    }
    memcpy(b->assets[at].digest, digest, sizeof(digest));
    b->assets[at].refusal = refusal;
    b->assets[at].bytes = copy;
    b->assets[at].length = length;
    b->asset_bytes = b->asset_bytes - held + length;
    ++b->generation;
    return LITRYN_OK;
}

static litryn_library_asset asset_view(const bank_asset *a)
{
    return (litryn_library_asset){a->path,    a->digest,  a->bytes,       a->length,
                                  a->refusal, a->outline, a->outline_rows};
}

/* Gives the asset at `path` the outline `copy` (owned, `rows` rows), unless it holds that one. */
static litryn_result attach_outline(litryn_library_bank *b, const char *path, uint32_t *copy,
                                    size_t rows, litryn_u64 before)
{
    for (size_t i = 0; i < b->asset_count; ++i)
    {
        bank_asset *a = &b->assets[i];
        if (strcmp(a->path, path))
        {
            continue;
        }
        if (a->outline && a->outline_rows == rows &&
            !memcmp(a->outline, copy, rows * 2 * sizeof(uint32_t)))
        {
            litryn_deallocate(b->allocator, copy, rows * 2 * sizeof(uint32_t), _Alignof(uint32_t));
            return LITRYN_OK; /* The same file's again: no new generation. */
        }
        if (before == UINT64_MAX)
        {
            litryn_deallocate(b->allocator, copy, rows * 2 * sizeof(uint32_t), _Alignof(uint32_t));
            return LITRYN_ERROR_OVERFLOW;
        }
        drop_outline(b, a);
        a->outline = copy;
        a->outline_rows = rows;
        b->generation = before + 1;
        return LITRYN_OK;
    }
    litryn_deallocate(b->allocator, copy, rows * 2 * sizeof(uint32_t), _Alignof(uint32_t));
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result copy_outline(litryn_library_bank *b, const uint32_t *spans, size_t rows,
                                  uint32_t **out)
{
    if (!b || !spans || !rows || rows > SIZE_MAX / (2 * sizeof(uint32_t)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    void *copy = NULL;
    TRY(litryn_allocate(b->allocator, rows * 2 * sizeof(uint32_t), _Alignof(uint32_t), &copy));
    memcpy(copy, spans, rows * 2 * sizeof(uint32_t));
    *out = copy;
    return LITRYN_OK;
}

litryn_result litryn_library_bank_supply_outline(litryn_library_bank *b, const char *path,
                                                 const uint32_t *spans, size_t rows)
{
    uint32_t *copy = NULL;
    TRY(path ? copy_outline(b, spans, rows, &copy) : LITRYN_ERROR_INVALID_ARGUMENT);
    return attach_outline(b, path, copy, rows, b->generation);
}

litryn_result litryn_library_bank_supply_image(litryn_library_bank *b, const char *path,
                                               const void *bytes, size_t length,
                                               const uint32_t *spans, size_t rows)
{
    if (!spans)
    {
        return litryn_library_bank_supply_asset(b, path, bytes, length);
    }
    uint32_t *copy = NULL;
    TRY(copy_outline(b, spans, rows, &copy));
    const litryn_u64 before = b->generation;
    const litryn_result r = litryn_library_bank_supply_asset(b, path, bytes, length);
    if (r != LITRYN_OK)
    {
        litryn_deallocate(b->allocator, copy, rows * 2 * sizeof(uint32_t), _Alignof(uint32_t));
        return r;
    }
    /* The file is there. New bytes and their outline count as one generation. */
    return attach_outline(b, path, copy, rows, before);
}

bool litryn_library_bank_asset(const litryn_library_bank *b, const char *path,
                               litryn_library_asset *out)
{
    for (size_t i = 0; b && i < b->asset_count; ++i)
    {
        if (!strcmp(b->assets[i].path, path))
        {
            *out = asset_view(b->assets + i);
            return true;
        }
    }
    return false;
}

/* A new file has the next slot reserved while the source change is planned. The old bank still
 * sees just the old slots, even if its table has room for both. */
struct litryn_library_addition
{
    litryn_library_bank pending;
};

litryn_result litryn_library_bank_stage_image(const litryn_library_bank *bank, const char *path,
                                              const void *bytes, size_t length,
                                              const uint32_t *spans, size_t rows,
                                              litryn_library_addition **out)
{
    litryn_library_asset present;
    if (!bank || !path || !out || litryn_library_bank_asset(bank, path, &present))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_library_addition *file = NULL;
    TRY(litryn_allocate(bank->allocator, sizeof(*file), _Alignof(litryn_library_addition),
                        (void **)&file));
    file->pending = *bank;
    litryn_result r = asset_room(&file->pending, true);
    if (r == LITRYN_OK)
    {
        r = litryn_library_bank_supply_image(&file->pending, path, bytes, length, spans, rows);
    }
    if (r != LITRYN_OK)
    {
        if (file->pending.assets != bank->assets)
        {
            litryn_deallocate(bank->allocator, file->pending.assets,
                              file->pending.asset_capacity * sizeof(bank_asset),
                              _Alignof(bank_asset));
        }
        litryn_deallocate(bank->allocator, file, sizeof(*file), _Alignof(litryn_library_addition));
        return r;
    }
    *out = file;
    return LITRYN_OK;
}

const litryn_library_bank *litryn_library_bank_for_trial(const litryn_library_bank *bank,
                                                         const litryn_library_addition *file)
{
    return file ? &file->pending : bank;
}

void litryn_library_bank_finish_image(litryn_library_bank *bank, litryn_library_addition *file,
                                      bool committed)
{
    if (!file)
    {
        return;
    }
    const litryn_library_bank *next = &file->pending;
    if (!committed)
    {
        bank_asset *last = next->assets + bank->asset_count;
        litryn_deallocate(bank->allocator, last->bytes, last->length, 1);
        drop_outline(bank, last);
        drop_path(bank, last->path);
    }
    if (next->assets != bank->assets)
    {
        const litryn_library_bank *drop = committed ? bank : next;
        if (drop->assets)
        {
            litryn_deallocate(bank->allocator, drop->assets,
                              drop->asset_capacity * sizeof(bank_asset), _Alignof(bank_asset));
        }
    }
    if (committed)
    {
        bank->assets = next->assets;
        bank->asset_capacity = next->asset_capacity;
        bank->asset_count = next->asset_count;
        bank->asset_bytes = next->asset_bytes;
        bank->generation = next->generation;
    }
    litryn_deallocate(bank->allocator, file, sizeof(*file), _Alignof(litryn_library_addition));
}

size_t litryn_library_bank_asset_count(const litryn_library_bank *b)
{
    return b ? b->asset_count : 0;
}

litryn_library_asset litryn_library_bank_asset_at(const litryn_library_bank *b, size_t index)
{
    return asset_view(b->assets + index);
}

litryn_library_module *litryn_library_bank_find(const litryn_library_bank *b, const char *path)
{
    for (size_t i = 0; b && i < b->count; ++i)
    {
        if (!strcmp(b->entries[i].path, path))
        {
            return b->entries[i].module;
        }
    }
    return NULL;
}

size_t litryn_library_bank_count(const litryn_library_bank *b)
{
    return b ? b->count : 0;
}

litryn_result litryn_library_bank_at(const litryn_library_bank *b, size_t index, const char **path,
                                     const litryn_library_module **module)
{
    if (!b || index >= b->count || !path || !module)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *path = b->entries[index].path;
    *module = b->entries[index].module;
    return LITRYN_OK;
}

litryn_u64 litryn_library_bank_generation(const litryn_library_bank *b)
{
    return b ? b->generation : 0;
}

void litryn_library_position(const litryn_library_module *m, size_t offset, size_t *line,
                             size_t *column)
{
    *line = 1;
    *column = 1;
    const size_t length = m && m->source ? litryn_source_length(m->source) : 0;
    const litryn_u64 revision = m && m->source ? litryn_source_revision(m->source) : 0;
    unsigned char held[256];
    size_t at = 0;
    bool carriage = false; /* A CR whose LF may begin the next window. */
    while (at < offset && at < length)
    {
        const size_t take = offset - at < sizeof(held) ? offset - at : sizeof(held);
        const size_t count = take < length - at ? take : length - at;
        if (litryn_source_copy(m->source, revision, at, count, held) != LITRYN_OK)
        {
            return;
        }
        for (size_t i = 0; i < count; ++i)
        {
            if (carriage && held[i] == '\n')
            {
                carriage = false;
                continue; /* CRLF ended its line at the CR. */
            }
            carriage = held[i] == '\r';
            const bool ending = held[i] == '\n' || held[i] == '\r';
            *line += ending ? 1 : 0;
            *column = ending ? 1 : *column + 1;
        }
        at += count;
    }
}

/* The single-segment name of a root call, or "" for anything else. */
static litryn_result root_name(const litryn_source *source, litryn_source_id id,
                               const litryn_authored_result *authored, litryn_authored_handle h,
                               char name[16])
{
    name[0] = 0;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    size_t segments;
    TRY(litryn_authored_result_construct(authored, h, &construct));
    if (!construct.has_name)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment_count(authored, construct.name, &segments));
    litryn_authored_origin spelled;
    if (segments == 1 &&
        litryn_authored_result_name_segment(authored, construct.name, 0, &spelled) == LITRYN_OK &&
        spelled.length < 16)
    {
        TRY(litryn_authored_result_copy_origin(authored, &spelled, id, source, name));
        name[spelled.length] = 0;
    }
    return LITRYN_OK;
}

/* `\include("path")`: exactly one string subject, no option and no body; *path is "" otherwise,
 * and *malformed whether the subject holds bytes that are not text, *run the first such run. */
static litryn_result include_path(const litryn_source *source, litryn_source_id id,
                                  const litryn_authored_result *authored, litryn_authored_handle h,
                                  litryn_allocator allocator, litryn_held_text *paths,
                                  const char **path, bool *valid_path, bool *malformed,
                                  litryn_authored_origin *run)
{
    *path = "";
    *valid_path = false;
    *malformed = false;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, h, &n));
    if (n.entry_count != 1 || (n.flags & LITRYN_AUTHORED_NODE_ERROR))
    {
        return LITRYN_OK;
    }
    litryn_authored_entry e;
    litryn_authored_node_info argument;
    TRY(litryn_authored_result_entry(authored, h, 0, &e));
    TRY(litryn_authored_result_node(authored, e.target, &argument));
    if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
        argument.kind != LITRYN_AUTHORED_POSITIONAL_ARGUMENT || argument.entry_count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_entry inner;
    litryn_authored_node_info value;
    TRY(litryn_authored_result_entry(authored, e.target, 0, &inner));
    TRY(litryn_authored_result_node(authored, inner.target, &value));
    if (value.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_string_malformed(source, id, authored, inner.target, malformed, run));
    if (*malformed)
    {
        return LITRYN_OK;
    }
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, allocator, 1, 1));
    litryn_flow_budget budget = {.max_visits = SIZE_MAX,
                                 .max_bytes = SIZE_MAX,
                                 .max_records = SIZE_MAX,
                                 .max_depth = 128,
                                 .max_logical = SIZE_MAX,
                                 .max_persistent_empty = SIZE_MAX};
    bool valid = false;
    size_t copied = 0;
    litryn_result r = litryn_authored_decode_string(source, id, authored, inner.target, &budget,
                                                    &decoded, &copied, &valid);
    if (r == LITRYN_OK && valid)
    {
        *valid_path = litryn_library_path_valid(decoded.data, decoded.length);
        /* A path the rule refuses is still named, whole, so the refusal can say which; an empty
         * one is "?". */
        r = decoded.length ? litryn_held_text_hold(paths, decoded.data, decoded.length, path)
                           : litryn_held_text_hold(paths, "?", 1, path);
    }
    litryn_vector_destroy(&decoded);
    return r;
}

/* One file of a book as the walk reads it: its bytes, syntax, id and its own lowering. */
typedef struct book_file
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_source_id id;
    const litryn_authored_result *authored;
} book_file;

typedef struct book_walk
{
    litryn_allocator allocator;
    const litryn_library_bank *bank;
    const char *own; /* The session's file's project path within its book; NULL: the main file. */
    book_file self;  /* The session's file: entry 0. */
    litryn_vector files; /* litryn_library_include: entry k + 1 is files[k]. */
    litryn_u32 own_parent;
    size_t own_at;
    bool own_reached;
    bool own_library; /* No file includes it; one \use's it. */
    /* The entries from the main file down (files grow, so never their addresses). */
    litryn_u32 chain[LITRYN_LIBRARY_INCLUDE_DEPTH + 2];
    litryn_publishing_report *report;
    bool refused;
    litryn_held_text paths; /* The book's files' paths, which it takes when it composes. */
} book_walk;

static litryn_library_include *walk_file(book_walk *w, litryn_u32 entry)
{
    return entry && entry <= w->files.length ? (litryn_library_include *)w->files.data + entry - 1
                                             : NULL;
}

/* A chain entry's path: the session's own file's when it is one (unknown for the main file's
 * own session), else its file's. */
static const char *walk_path(book_walk *w, litryn_u32 entry)
{
    const litryn_library_include *file = walk_file(w, entry);
    return file ? file->path : entry == 0 ? w->own : NULL;
}

/* A refusal at an \include. In the session's own file it stands at that \include; in another
 * file of the book it stands at `top` (the session's \include leading there, or the start of
 * the session's file), naming the file holding it with its line and column there. */
static litryn_result walk_refuse(book_walk *w, litryn_authored_origin top,
                                 litryn_authored_origin at, litryn_publishing_outcome outcome,
                                 litryn_publishing_hint hint,
                                 litryn_publishing_dependency_kind dependency, const char *path)
{
    litryn_publishing_report *report = w->report;
    w->refused = true;
    const litryn_held_text text = report->text; /* The report's, kept across its reset. */
    const litryn_library_include *holder = walk_file(w, at.source_entry);
    if (!holder || dependency == LITRYN_PUBLISHING_DEPENDENCY_MISSING ||
        dependency == LITRYN_PUBLISHING_DEPENDENCY_INCLUDED)
    {
        *report = (litryn_publishing_report){
            .outcome = outcome, .origin = holder ? top : at, .hint = hint, .text = text};
        if (outcome == LITRYN_PUBLISHING_DEPENDENCY)
        {
            report->dependency.kind = dependency;
            report->dependency.include = true;
            return litryn_held_text_copy(&report->text, path, &report->dependency.path);
        }
        return LITRYN_OK;
    }
    *report = (litryn_publishing_report){
        .outcome = LITRYN_PUBLISHING_DEPENDENCY, .origin = top, .hint = hint, .text = text};
    report->dependency.kind = LITRYN_PUBLISHING_DEPENDENCY_INCLUDED;
    report->dependency.include = true;
    TRY(litryn_held_text_copy(&report->text, holder->path, &report->dependency.path));
    report->dependency.start = at.start;
    report->dependency.length = at.length;
    litryn_library_position(holder->module, at.start, &report->dependency.line,
                            &report->dependency.column);
    report->dependency.message = hint != LITRYN_PUBLISHING_HINT_NONE
                                     ? litryn_publishing_hint_message(hint)
                                     : "this \\include names no valid project path";
    return LITRYN_OK;
}

/* The cycle's files, "a.litryn > b.litryn > a.litryn", whole, held by the report. */
static litryn_result walk_chain(book_walk *w, size_t depth, const char *closing)
{
    litryn_spelling chain;
    litryn_spelling_init(&chain, w->allocator);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i <= depth + 1; ++i)
    {
        const char *path = i <= depth ? walk_path(w, w->chain[i]) : closing;
        r = litryn_spelling_add(&chain, i ? " > " : "");
        r = r == LITRYN_OK ? litryn_spelling_add(&chain, path && *path ? path : "the main file")
                           : r;
    }
    r = r == LITRYN_OK ? litryn_held_text_hold(&w->report->text, chain.bytes, chain.length,
                                               &w->report->dependency.chain)
                       : r;
    litryn_spelling_destroy(&chain);
    return r;
}

/* Each root \include of one file of the book, depth first: the file it names is found (the
 * session's own when it names that, else the bank's), checked and walked in turn. */
static litryn_result walk(book_walk *w, const book_file *file, litryn_u32 entry, size_t depth,
                          litryn_authored_origin top)
{
    litryn_authored_handle root;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_root_content(file->authored, &root));
    TRY(litryn_authored_result_node(file->authored, root, &info));
    for (size_t i = 0; i < info.child_count && !w->refused; ++i)
    {
        litryn_authored_handle h;
        char name[16];
        TRY(litryn_authored_result_child(file->authored, root, i, &h));
        TRY(root_name(file->source, file->id, file->authored, h, name));
        if (strcmp(name, "include"))
        {
            continue;
        }
        litryn_library_include include = {.parent = entry};
        TRY(litryn_authored_result_whole(file->authored, h, &include.whole));
        include.whole.source_entry = entry; /* Its own lowering's origins are entry 0. */
        const litryn_authored_origin here = entry ? top : include.whole;
        bool valid = false, malformed = false;
        litryn_authored_origin run = {0};
        TRY(include_path(file->source, file->id, file->authored, h, w->allocator, &w->paths,
                         &include.path, &valid, &malformed, &run));
        if (malformed)
        {
            /* A path holding bytes that are not text names no file: refused as one naming none, at
             * the run (3380). */
            run.source_entry = entry;
            TRY(walk_refuse(w, entry ? top : run, run, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_MALFORMED_TEXT,
                            LITRYN_PUBLISHING_DEPENDENCY_NONE, ""));
            break;
        }
        if (!include.path[0])
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_INCLUDE_FORM, LITRYN_PUBLISHING_DEPENDENCY_NONE,
                            ""));
            break;
        }
        if (!valid)
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_DEPENDENCY,
                            LITRYN_PUBLISHING_HINT_NONE, LITRYN_PUBLISHING_DEPENDENCY_PATH,
                            include.path));
            break;
        }
        /* A file its own chain holds closes a cycle: named before "included twice". */
        bool cycle = false;
        for (size_t k = 0; k <= depth; ++k)
        {
            const char *path = walk_path(w, w->chain[k]);
            cycle = cycle || (path && !strcmp(path, include.path));
        }
        if (cycle)
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_INCLUDE_CYCLE, LITRYN_PUBLISHING_DEPENDENCY_NONE,
                            ""));
            TRY(walk_chain(w, depth, include.path));
            break;
        }
        /* A book's files are as many as it includes; a file's entry is 32 bits wide. */
        if (depth + 1 > LITRYN_LIBRARY_INCLUDE_DEPTH || w->files.length + 1 >= UINT32_MAX)
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_INCLUDE_LIMIT, LITRYN_PUBLISHING_DEPENDENCY_NONE,
                            ""));
            break;
        }
        const bool own = w->own && !strcmp(include.path, w->own);
        litryn_library_module *module =
            own ? NULL : litryn_library_bank_find(w->bank, include.path);
        if (!own && !module)
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_DEPENDENCY,
                            LITRYN_PUBLISHING_HINT_NONE, LITRYN_PUBLISHING_DEPENDENCY_MISSING,
                            include.path));
            break;
        }
        bool repeated = own && w->own_reached;
        for (size_t k = 0; !own && k < w->files.length; ++k)
        {
            repeated =
                repeated || ((const litryn_library_include *)w->files.data)[k].module == module;
        }
        if (repeated)
        {
            TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_UNSUPPORTED,
                            LITRYN_PUBLISHING_HINT_INCLUDE_REPEATED,
                            LITRYN_PUBLISHING_DEPENDENCY_NONE, ""));
            break;
        }
        book_file next = w->self;
        litryn_u32 next_entry = 0;
        if (!own)
        {
            const litryn_library_view view = litryn_library_module_view(module);
            if (view.problem.outcome == LITRYN_LIBRARY_SYNTAX || !view.authored)
            {
                TRY(walk_refuse(w, here, include.whole, LITRYN_PUBLISHING_DEPENDENCY,
                                LITRYN_PUBLISHING_HINT_NONE, LITRYN_PUBLISHING_DEPENDENCY_INCLUDED,
                                include.path));
                w->report->dependency.start = view.problem.start;
                w->report->dependency.length = view.problem.length;
                w->report->dependency.line = view.problem.line;
                w->report->dependency.column = view.problem.column;
                w->report->dependency.message = view.problem.message;
                break;
            }
            next = (book_file){view.source, view.syntax, view.source_id, view.authored};
            litryn_library_module_retain(module);
            include.module = module;
            if (litryn_vector_append(&w->files, &include, 1) != LITRYN_OK)
            {
                litryn_library_module_release(module);
                return LITRYN_ERROR_OUT_OF_MEMORY;
            }
            next_entry = (litryn_u32)w->files.length;
        }
        else
        {
            w->own_reached = true;
            w->own_parent = entry;
            w->own_at = include.whole.start;
        }
        w->chain[depth + 1] = next_entry;
        TRY(walk(w, &next, next_entry, depth + 1, next_entry ? here : include.whole));
    }
    return LITRYN_OK;
}

void litryn_library_book_destroy(litryn_library_book *b)
{
    if (!b)
    {
        return;
    }
    litryn_authored_result_destroy(b->authored);
    for (size_t i = 0; b->files && i < b->count; ++i)
    {
        litryn_library_module_release((litryn_library_module *)b->files[i].module);
    }
    if (b->files)
    {
        litryn_deallocate(b->allocator, b->files, b->count * sizeof(*b->files),
                          _Alignof(litryn_library_include));
    }
    litryn_held_text_destroy(&b->paths);
    *b = (litryn_library_book){0};
}

const litryn_library_include *litryn_library_book_file(const litryn_library_book *b,
                                                       litryn_authored_origin origin)
{
    return b && origin.source_entry != 0 && origin.source_entry <= b->count
               ? b->files + origin.source_entry - 1
               : NULL;
}

/* The file the session's own file includes that leads to an origin's file (itself, or the one
 * whose files hold it), or NULL for the session's own bytes and for a file it does not lead to. */
static const litryn_library_include *litryn_library_book_top(const litryn_library_book *b,
                                                             litryn_authored_origin origin)
{
    const litryn_library_include *file = litryn_library_book_file(b, origin);
    for (size_t step = 0; file && file->parent != 0 && step <= b->count; ++step)
    {
        file = file->parent == LITRYN_AUTHORED_SPLICE_ROOT
                   ? NULL
                   : litryn_library_book_file(b, file->whole);
    }
    return file && file->parent == 0 ? file : NULL;
}

litryn_authored_origin litryn_library_book_place(const litryn_library_book *b,
                                                 litryn_authored_origin origin)
{
    if (!origin.source_entry)
    {
        return origin;
    }
    const litryn_library_include *top = litryn_library_book_top(b, origin);
    return top ? top->whole : (litryn_authored_origin){0};
}

/* Whether a file of the book (the main file or one it includes, all from the bank) \use's the
 * library at `own`. */
static litryn_result book_uses(book_walk *w, const char *own, bool *out)
{
    *out = false;
    const litryn_library_include *files = w->files.data;
    for (size_t i = 0; i < w->files.length && !*out; ++i)
    {
        const litryn_library_view view = litryn_library_module_view(files[i].module);
        litryn_vector uses = {0};
        litryn_held_text names;
        litryn_held_text_init(&names, w->allocator);
        const litryn_result r = litryn_library_declared_uses(
            w->allocator, view.source, view.source_id, view.authored, w->bank, &uses, &names);
        const litryn_library_use *u = uses.data;
        for (size_t k = 0; r == LITRYN_OK && k < uses.length && !*out; ++k)
        {
            *out = !strcmp(u[k].path, own);
        }
        litryn_vector_destroy(&uses);
        litryn_held_text_destroy(&names);
        TRY(r);
    }
    return LITRYN_OK;
}

/* Each library a composed file `\\use`s that declares artworks (LANGUAGE §7 "Project-local
 * libraries"), once, after the first `\\use` naming it: a file of the composition whose
 * `\\artwork` declarations alone stand there (litryn_library_include.used). */
static litryn_result book_libraries(book_walk *w)
{
    const size_t included = w->files.length;
    for (size_t f = 0; f <= included; ++f)
    {
        book_file file = w->self;
        if (f == 0 && (w->own_library || (w->own && !w->own_reached)))
        {
            continue; /* The session's own file is no file of the book. */
        }
        if (f)
        {
            const litryn_library_view view = litryn_library_module_view(
                ((const litryn_library_include *)w->files.data)[f - 1].module);
            file = (book_file){view.source, view.syntax, view.source_id, view.authored};
        }
        litryn_vector uses = {0};
        litryn_held_text names;
        litryn_held_text_init(&names, w->allocator);
        litryn_result r = litryn_library_declared_uses(w->allocator, file.source, file.id,
                                                       file.authored, w->bank, &uses, &names);
        const litryn_library_use *u = uses.data;
        for (size_t k = 0; r == LITRYN_OK && k < uses.length; ++k)
        {
            if (u[k].status != LITRYN_LIBRARY_USE_READY || !u[k].module || !u[k].module->artworks)
            {
                continue;
            }
            bool composed = false;
            for (size_t i = included; i < w->files.length; ++i)
            {
                composed = composed ||
                           ((const litryn_library_include *)w->files.data)[i].module == u[k].module;
            }
            if (composed)
            {
                continue;
            }
            litryn_library_include library = {
                .whole = u[k].whole, .parent = (litryn_u32)f, .module = u[k].module, .used = true};
            library.whole.source_entry = (litryn_u32)f;
            r = litryn_held_text_copy(&w->paths, u[k].path, &library.path);
            if (r != LITRYN_OK)
            {
                break;
            }
            litryn_library_module_retain((litryn_library_module *)u[k].module);
            r = litryn_vector_append(&w->files, &library, 1);
            if (r != LITRYN_OK)
            {
                litryn_library_module_release((litryn_library_module *)u[k].module);
            }
        }
        litryn_vector_destroy(&uses);
        litryn_held_text_destroy(&names);
        TRY(r);
    }
    return LITRYN_OK;
}

litryn_result litryn_library_book_compose(litryn_allocator allocator, const litryn_source *source,
                                          const litryn_syntax_tree *syntax, litryn_source_id id,
                                          const litryn_authored_result *authored,
                                          const litryn_library_bank *bank, const char *book,
                                          const char *own, litryn_library_book *out,
                                          litryn_publishing_report *report)
{
    if (!out || !report || !source || !syntax || !authored ||
        !litryn_allocator_is_valid(allocator) || (!book != !own))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_library_book){.allocator = allocator};
    *report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
    litryn_held_text_init(&report->text, allocator);
    book_walk w = {.allocator = allocator,
                   .bank = bank,
                   .own = own,
                   .self = {source, syntax, id, authored},
                   .own_parent = LITRYN_AUTHORED_SPLICE_ROOT,
                   .report = report};
    litryn_held_text_init(&w.paths, allocator);
    litryn_result r = litryn_vector_init(&w.files, allocator, sizeof(litryn_library_include),
                                         _Alignof(litryn_library_include));
    if (r == LITRYN_OK && !book)
    {
        w.chain[0] = 0; /* The main file: its own path is not known here. */
        r = walk(&w, &w.self, 0, 0, (litryn_authored_origin){0});
    }
    else if (r == LITRYN_OK)
    {
        /* An included file within its book: the walk starts at the book's main file, read from
         * the bank and never edited here, and finds this file among the ones it includes. */
        litryn_library_module *main = litryn_library_bank_find(bank, book);
        const litryn_library_view view =
            main ? litryn_library_module_view(main) : (litryn_library_view){0};
        litryn_library_include file = {.parent = LITRYN_AUTHORED_SPLICE_ROOT, .module = main};
        r = litryn_held_text_copy(&w.paths, book, &file.path);
        if (r == LITRYN_OK &&
            (!main || !litryn_library_path_valid((const unsigned char *)book, strlen(book))))
        {
            r = walk_refuse(&w, (litryn_authored_origin){0}, (litryn_authored_origin){0},
                            LITRYN_PUBLISHING_DEPENDENCY, LITRYN_PUBLISHING_HINT_NONE,
                            LITRYN_PUBLISHING_DEPENDENCY_MISSING, book);
        }
        else if (r == LITRYN_OK &&
                 (view.problem.outcome == LITRYN_LIBRARY_SYNTAX || !view.authored))
        {
            r = walk_refuse(&w, (litryn_authored_origin){0}, (litryn_authored_origin){0},
                            LITRYN_PUBLISHING_DEPENDENCY, LITRYN_PUBLISHING_HINT_NONE,
                            LITRYN_PUBLISHING_DEPENDENCY_INCLUDED, book);
            report->dependency.line = view.problem.line;
            report->dependency.column = view.problem.column;
            report->dependency.message = view.problem.message;
        }
        else if (r == LITRYN_OK)
        {
            litryn_library_module_retain(main);
            r = litryn_vector_append(&w.files, &file, 1);
            if (r != LITRYN_OK)
            {
                litryn_library_module_release(main);
            }
            const book_file root = {view.source, view.syntax, view.source_id, view.authored};
            w.chain[0] = 1;
            if (r == LITRYN_OK)
            {
                r = walk(&w, &root, 1, 0, (litryn_authored_origin){0});
            }
            if (r == LITRYN_OK && !w.refused && !w.own_reached)
            {
                r = book_uses(&w, own, &w.own_library);
            }
            if (r == LITRYN_OK && !w.refused && !w.own_reached && !w.own_library)
            {
                r = walk_refuse(&w, (litryn_authored_origin){0}, (litryn_authored_origin){0},
                                LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_BOOK_DETACHED,
                                LITRYN_PUBLISHING_DEPENDENCY_NONE, "");
            }
        }
    }
    if (r == LITRYN_OK && !w.refused)
    {
        r = book_libraries(&w);
    }
    litryn_library_book composed = {
        .allocator = allocator, .count = w.files.length, .library = w.own_library};
    litryn_authored_splice *splices = NULL;
    const size_t count = w.files.length + 1;
    if (r == LITRYN_OK && !w.refused && w.files.length)
    {
        r = litryn_allocate(allocator, w.files.length * sizeof(*composed.files),
                            _Alignof(litryn_library_include), (void **)&composed.files);
        if (r == LITRYN_OK)
        {
            memcpy(composed.files, w.files.data, w.files.length * sizeof(*composed.files));
            w.files.length = 0; /* The book retains its modules now. */
            r = litryn_allocate(allocator, count * sizeof(*splices),
                                _Alignof(litryn_authored_splice), (void **)&splices);
        }
        if (r == LITRYN_OK)
        {
            splices[0] = (litryn_authored_splice){
                .source = source,
                .syntax = syntax,
                .id = id,
                .parent = w.own_library ? LITRYN_AUTHORED_SPLICE_DETACHED : w.own_parent,
                .at = w.own_at};
            for (size_t i = 0; i < composed.count; ++i)
            {
                const litryn_library_include *f = composed.files + i;
                const litryn_library_view view = litryn_library_module_view(f->module);
                splices[i + 1] = (litryn_authored_splice){.source = view.source,
                                                          .syntax = view.syntax,
                                                          .id = view.source_id,
                                                          .parent = f->parent,
                                                          .at = f->whole.start,
                                                          .artworks = f->used};
            }
            r = litryn_authored_lower_composed(allocator, splices, count, &composed.authored);
        }
    }
    if (splices)
    {
        litryn_deallocate(allocator, splices, count * sizeof(*splices),
                          _Alignof(litryn_authored_splice));
    }
    for (size_t i = 0; i < w.files.length; ++i)
    {
        litryn_library_module_release(
            (litryn_library_module *)((const litryn_library_include *)w.files.data)[i].module);
    }
    litryn_vector_destroy(&w.files);
    if (r != LITRYN_OK || w.refused || !composed.count)
    {
        litryn_library_book_destroy(&composed);
        litryn_held_text_destroy(&w.paths);
        if (r != LITRYN_OK)
        {
            litryn_publishing_report_destroy(report);
        }
        return r;
    }
    composed.paths = w.paths; /* The book's files' paths are its own now. */
    *out = composed;
    return LITRYN_OK;
}
