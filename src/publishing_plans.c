/* Source plans for fields and values: format options, field and paper edits, sequence settings,
 * records, paragraph and property spellings, frame geometry, value settings and spellings. */
#include "document_config.h"
#include "library.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include "source_form.h"
#include "source_length.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

/* The value a name refers to in this collection, resolving it on first use. */
static bool opentype_spelling(litryn_presentation_property field, const unsigned char *text,
                              size_t length);
static bool tracking_spelling(const unsigned char *text, size_t length);
static bool transform_spelling(litryn_presentation_property field, const unsigned char *text,
                               size_t length);
static bool text_line_spelling(const unsigned char *text, size_t length);

litryn_result litryn_publish_scan_comment(void *user, const unsigned char *bytes, size_t count)
{
    comment_scan *s = user;
    for (size_t i = 0; i < count; ++i)
    {
        s->found |= s->previous && bytes[i] == '-';
        s->previous = bytes[i] == '-';
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_mutation_size(const litryn_source *source,
                                           const litryn_source_edit *edits, size_t count)
{
    const size_t length = litryn_source_length(source);
    size_t removed = 0;
    size_t added = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (edits[i].delete_length > length - removed)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (edits[i].insert_length > SIZE_MAX - added)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        removed += edits[i].delete_length;
        added += edits[i].insert_length;
    }
    return added > SIZE_MAX - (length - removed) ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
}

/* A story with a declaration of its own, which edits can name: not a repeated copy, nor a
 * frame's own text, which has no options, list or further frames. */
bool litryn_publish_declared_story(const litryn_publishing *p, size_t at)
{
    return at < p->single_story_count &&
           !((const litryn_publishing_story *)p->stories.data)[at].own;
}

/* A field's new bytes: its value replacing one, or `name: value` written at its place. */
static int field_spelling(char *out, size_t capacity, const litryn_form_place *place, bool compact,
                          const char *name, const char *spelling)
{
    return place ? snprintf(out, capacity, "%s%s%s%s%s", place->before, name,
                            litryn_form_colon(compact), spelling, place->after)
                 : snprintf(out, capacity, "%s", spelling);
}

static litryn_result blank_bytes(void *user, const unsigned char *bytes, size_t count)
{
    bool *blank = user;
    for (size_t i = 0; i < count; ++i)
    {
        *blank =
            *blank && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n');
    }
    return LITRYN_OK;
}

/* Whether source bytes hold only blank text, refusing a comment among them. */
litryn_result litryn_publish_blank_span(const litryn_source *source, litryn_u64 revision,
                                        size_t start, size_t length, bool *blank)
{
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, start, length, litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *blank = true;
    return litryn_source_visit(source, revision, start, length, blank_bytes, blank);
}

/* Write a text owner's `text-style:` (LANGUAGE §4, §6), the style its text starts in: ""
 * removes it. One edit; its text is untouched. */
litryn_result litryn_publishing_story_style(const litryn_publishing *p, const litryn_source *source,
                                            litryn_source_id id, litryn_u64 revision,
                                            const char *object, const char *style, char *bytes,
                                            size_t capacity, litryn_source_edit out[2],
                                            size_t *count)
{
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !object || !style || !bytes || !out || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->stories, object);
    if (!litryn_publish_declared_story(p, at) || (style[0] && find(&p->styles, style) == SIZE_MAX))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_story *t = &((const litryn_publishing_story *)p->stories.data)[at];
    if (t->text.source_entry || !t->owner_options.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    if (!strcmp(style, t->text_style))
    {
        *count = 0;
        return LITRYN_OK;
    }
    litryn_source_edit edit;
    if (!style[0])
    {
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, t->text_style_binding, &gone));
        edit = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
    }
    else
    {
        TRY(litryn_publish_field_edit(source, revision, t->owner_options, t->text_style_value,
                                      t->style_option, style, bytes, capacity, &edit));
    }
    out[0] = edit;
    *count = 1;
    return LITRYN_OK;
}

/* The generated options `bytes` spells, formatted, appended to `out` however long. Text in braces
 * among them, a header's, a footer's or a use's body, keeps its bytes. */
litryn_result litryn_publish_format_options(const char *bytes, size_t length, const char *eol,
                                            bool compact, litryn_spelling *out)
{
    size_t depth = 0;
    size_t text = 0; /* Open braces. */
    bool quoted = false;
    bool escaped = false;
    const size_t newline = strlen(eol);
    const size_t base = out->length;
    for (size_t i = 0; i < length; ++i)
    {
        const char c = bytes[i];
        if (text || (!quoted && c == '{'))
        {
            TRY(litryn_spelling_append(out, &c, 1));
            if (!escaped && (c == '{' || c == '}'))
            {
                text = c == '{' ? text + 1 : text - 1;
            }
            escaped = !escaped && c == '\\';
            continue;
        }
        const bool syntax = !quoted;
        if (compact && syntax && depth && (c == ' ' || c == '\r' || c == '\n' || c == '\t'))
        {
            size_t next = i + 1;
            while (next < length && (bytes[next] == ' ' || bytes[next] == '\r' ||
                                     bytes[next] == '\n' || bytes[next] == '\t'))
            {
                ++next;
            }
            const char previous = out->length > base ? out->bytes[out->length - 1] : 0;
            if (previous == '(' || previous == ',' || previous == ':' ||
                (next < length && (bytes[next] == ')' || bytes[next] == ',')))
            {
                continue;
            }
        }
        if (syntax && c == ')')
        {
            if (!depth)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            --depth;
        }
        char *at;
        if (!compact && syntax && c == ')')
        {
            TRY(litryn_spelling_extend(out, newline + 2 * depth, &at));
            memcpy(at, eol, newline);
            memset(at + newline, ' ', 2 * depth);
        }
        TRY(litryn_spelling_append(out, &c, 1));
        if (quoted)
        {
            if (escaped)
            {
                escaped = false;
            }
            else if (c == '\\')
            {
                escaped = true;
            }
            else if (c == '"')
            {
                quoted = false;
            }
        }
        else if (c == '"')
        {
            quoted = true;
        }
        if (syntax && c == '(')
        {
            ++depth;
        }
        if (!compact && syntax && (c == '(' || c == ','))
        {
            TRY(litryn_spelling_extend(out, newline + 2 * depth, &at));
            memcpy(at, eol, newline);
            memset(at + newline, ' ', 2 * depth);
        }
        else if (!compact && syntax && c == ':')
        {
            TRY(litryn_spelling_append(out, " ", 1));
        }
    }
    return depth || text || quoted ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

/* Only fresh declarations emitted by this module enter this printer. Retained
 * source and Content are never parsed, normalized or serialized here. Stage the
 * complete spelling before publishing it to the caller's transaction buffer. */
litryn_result litryn_publish_format_generated_options(litryn_allocator allocator, char *bytes,
                                                      size_t length, size_t capacity,
                                                      const char *eol, bool compact,
                                                      size_t *out_length)
{
    litryn_spelling formatted;
    litryn_spelling_init(&formatted, allocator);
    litryn_result r = litryn_publish_format_options(bytes, length, eol, compact, &formatted);
    if (r == LITRYN_OK && formatted.length >= capacity)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        memcpy(bytes, formatted.bytes, formatted.length + 1);
        *out_length = formatted.length;
    }
    litryn_spelling_destroy(&formatted);
    return r;
}

litryn_result litryn_publish_field_edit(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin record, litryn_authored_origin value,
                                        const char *name, const char *spelling, char *bytes,
                                        size_t capacity, litryn_source_edit *out)
{
    /* A new field goes after a subject; a declaration without options, `\\document`, takes its
     * first in a new list right after its name. */
    const bool compact = litryn_form_compact(source, revision, record, false);
    litryn_form_place at = {.start = value.start};
    if (!value.length && (record.length || record.start))
    {
        TRY(litryn_publish_next_option(source, revision, record, compact, &at));
    }
    /* Measured first and written into the caller's bytes last: a value is as long as its spelling,
     * and a refused edit leaves the bytes untouched. */
    const litryn_form_place *const place = value.length ? NULL : &at;
    const int length = field_spelling(NULL, 0, place, compact, name, spelling);
    if (length < 0 || (size_t)length >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!record.length && (!record.start || value.length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    comment_scan scan = {0};
    if (value.length)
    {
        TRY(litryn_source_visit(source, revision, value.start, value.length,
                                litryn_publish_scan_comment, &scan));
    }
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_source_edit edit = {.start = at.start,
                               .delete_length = value.length,
                               .insert = bytes,
                               .insert_length = (size_t)length};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    field_spelling(bytes, capacity, place, compact, name, spelling);
    edit.insert_length = compact ? litryn_form_tight(bytes, edit.insert_length) : (size_t)length;
    *out = edit;
    return LITRYN_OK;
}

/* Place a fresh declaration after the last declaration, or at the head of a source
 * with none (after a BOM), so a bare document's prose keeps following it. */
litryn_result litryn_publish_declaration_edit(const litryn_publishing *p,
                                              const litryn_source *source, litryn_u64 revision,
                                              const char *spelling, size_t length, char *bytes,
                                              size_t capacity, litryn_source_edit *out)
{
    const char *eol = litryn_form_line_ending(p->source, p->revision);
    const size_t newline = strlen(eol);
    size_t start = p->frames_close;
    size_t lead = newline;
    size_t tail = 0;
    if (!p->declarations.length)
    {
        unsigned char head[3] = {0};
        const size_t total = litryn_source_length(source);
        if (total >= 3)
        {
            TRY(litryn_source_copy(source, revision, 0, 3, head));
        }
        start = total >= 3 && !memcmp(head, "\xef\xbb\xbf", 3) ? 3 : 0;
        lead = 0;
        tail = total > start ? 2 * newline : newline;
    }
    if (length > capacity || lead + tail > capacity - length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_edit edit = {
        .start = start, .insert = bytes, .insert_length = lead + length + tail};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    memcpy(bytes, eol, lead);
    memcpy(bytes + lead, spelling, length);
    for (size_t at = 0; at < tail; at += newline)
    {
        memcpy(bytes + lead + length + at, eol, newline);
    }
    *out = edit;
    return LITRYN_OK;
}

/* A frame's or paginate's `column-balance` (LANGUAGE §5) set on or off: on writes `true`, over
 * a written `false` or as a new option; off removes the option with one separating comma. */
litryn_result litryn_publish_balance_edit(const litryn_publishing *p, const litryn_source *source,
                                          litryn_u64 revision, litryn_authored_origin declaration,
                                          bool current, litryn_authored_origin value,
                                          litryn_authored_origin binding, bool balance, char *bytes,
                                          size_t capacity, litryn_source_edit *out)
{
    if (balance == current)
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    if (binding.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, binding.start, binding.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (litryn_publishing_reads_value(p, value))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
    }
    if (balance)
    {
        return litryn_publish_field_edit(source, revision, declaration, value, "column-balance",
                                         "true", bytes, capacity, out);
    }
    litryn_authored_origin gone;
    TRY(litryn_publish_option_removal(source, revision, binding, &gone));
    litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    *out = edit;
    return LITRYN_OK;
}

/* One edge of a paginate's own `bleed:` (LANGUAGE §7, Insets), from Properties: its
 * entry in a record, or a new entry there; no `bleed:` gains a record of that edge (the others
 * stay the document's); one length becomes the record of all four with this edge changed. An
 * edge an inside or outside entry decides by side is refused: that record is source's. */
/* A written value's bytes as a NUL-terminated spelling, refusing one holding a comment. */
static litryn_result origin_spelling(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin origin, char *out, size_t size)
{
    if (!origin.length || origin.length >= size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, origin.start, origin.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_source_copy(source, revision, origin.start, origin.length, out));
    out[origin.length] = 0;
    return LITRYN_OK;
}

static litryn_result bleed_edge_edit(const litryn_publishing *p, const litryn_source *source,
                                     litryn_u64 revision, const litryn_publishing_sequence *t,
                                     unsigned edge, litryn_quantity_length value, unsigned unit,
                                     char *bytes, size_t capacity, litryn_source_edit *out)
{
    static const char *const edges[] = {"top", "right", "bottom", "left"};
    if (!litryn_quantity_is_valid(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}) ||
        value.absolute.negative || value.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((edge == 1 || edge == 3) && (t->bleed_edges.set & 0x30u))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    if ((t->bleed_edges.set & (1u << edge)) && same_length(value, t->bleed_edges.v[edge]))
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    char spelling[64];
    TRY(litryn_form_length(spelling, sizeof(spelling), value, unit,
                           litryn_form_unit(source, revision, t->bleed_origin, t->whole)));
    const bool compact = litryn_form_compact(source, revision, t->whole, false);
    if (!t->bleed_origin.length)
    {
        char record[96];
        const int k = snprintf(record, sizeof(record), "(%s%s%s)", edges[edge],
                               litryn_form_colon(compact), spelling);
        if (k < 0 || (size_t)k >= sizeof(record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        return litryn_publish_field_edit(source, revision, t->whole, t->bleed_origin, "bleed",
                                         record, bytes, capacity, out);
    }
    if (t->bleed_record)
    {
        if (litryn_publishing_reads_value(p, t->bleed_origins[edge]))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        return litryn_publish_field_edit(source, revision, t->bleed_origin, t->bleed_origins[edge],
                                         edges[edge], spelling, bytes, capacity, out);
    }
    if (litryn_publishing_reads_value(p, t->bleed_origin))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    char record[160];
    size_t used = 0;
    char kept[64];
    TRY(origin_spelling(source, revision, t->bleed_origin, kept, sizeof(kept)));
    for (size_t i = 0; i < 4; ++i)
    {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "%s%s%s", i ? litryn_form_comma(compact) : "(", edges[i],
                 litryn_form_colon(compact));
        /* The other edges keep the one length as it is written. */
        const int k = snprintf(record + used, sizeof(record) - used, "%s%s", prefix,
                               i == edge ? spelling : kept);
        if (k < 0 || (size_t)k >= sizeof(record) - used - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)k;
    }
    record[used++] = ')';
    record[used] = 0;
    return litryn_publish_field_edit(source, revision, t->whole, t->bleed_origin, "bleed", record,
                                     bytes, capacity, out);
}

/* The options a named paper replaces on a paginate writing `width:` or `height:` (LANGUAGE §7:
 * those two stand beside no `size:`): the first written of them becomes `size: name`, its
 * spacing kept, and the other and any `size:` go with their separators. Up to three spans in
 * source order; a comment in one of them is `*comment`. */
static litryn_result paper_spans(const litryn_source *source, litryn_u64 revision,
                                 const litryn_publishing_sequence *t,
                                 litryn_authored_origin span[3], size_t *count, bool *comment)
{
    static const char *const names[] = {"width", "height"};
    litryn_authored_origin binding[2] = {{0}};
    size_t first = 2;
    for (size_t i = 0; i < 2; ++i)
    {
        if (t->origins[i].length &&
            litryn_publish_option_binding(source, revision, names[i], t->origins[i], &binding[i]) !=
                LITRYN_OK)
        {
            /* Not `name: value` with blanks between: a comment there is the refusal's reason. */
            size_t at = t->origins[i].start;
            char byte = 0;
            while (at && byte != ',' && byte != '(')
            {
                TRY(litryn_publish_source_byte(source, revision, --at, &byte));
            }
            comment_scan scan = {0};
            TRY(litryn_source_visit(source, revision, at, t->origins[i].start - at,
                                    litryn_publish_scan_comment, &scan));
            *count = 0;
            *comment = scan.found;
            return scan.found ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (t->origins[i].length)
        {
            first = first == 2 || binding[i].start < binding[first].start ? i : first;
        }
    }
    *count = 0;
    *comment = false;
    span[(*count)++] = binding[first];
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_authored_origin gone = i < 2 ? binding[i] : t->size_binding;
        if (i != first && gone.length)
        {
            TRY(litryn_publish_binding_removal(source, revision, gone, &span[*count]));
            ++*count;
        }
    }
    for (size_t i = 1; i < *count; ++i) /* Source order: at most three. */
    {
        for (size_t k = i; k && span[k].start < span[k - 1].start; --k)
        {
            const litryn_authored_origin swap = span[k];
            span[k] = span[k - 1];
            span[k - 1] = swap;
        }
    }
    for (size_t i = 0; i < *count; ++i)
    {
        if (i && span[i].start < span[i - 1].start + span[i - 1].length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, span[i].start, span[i].length,
                                litryn_publish_scan_comment, &scan));
        *comment = *comment || scan.found;
    }
    return LITRYN_OK;
}

/* Why a named paper is refused on this paginate (litryn_publishing_paper_problem). */
unsigned litryn_publishing_paper_problem(const litryn_publishing *p, const litryn_source *source,
                                         litryn_u64 revision, const char *sequence)
{
    const size_t at = p && source && sequence ? find(&p->sequences, sequence) : SIZE_MAX;
    if (at == SIZE_MAX)
    {
        return 0;
    }
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)p->sequences.data + at;
    litryn_authored_origin span[3];
    size_t count = 0;
    bool comment = false;
    return (t->origins[LITRYN_PUBLISHING_SEQUENCE_WIDTH].length ||
            t->origins[LITRYN_PUBLISHING_SEQUENCE_HEIGHT].length) &&
                   paper_spans(source, revision, t, span, &count, &comment) == LITRYN_OK && comment
               ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAPER_COMMENT
               : 0;
}

/* A named paper replacing `width:` and `height:` in one edit: each span rewritten, the bytes
 * between them kept exactly. */
static litryn_result paper_replacement(const litryn_source *source, litryn_u64 revision,
                                       const litryn_publishing_sequence *t, const char *name,
                                       char *bytes, size_t capacity, litryn_source_edit *out)
{
    litryn_authored_origin span[3];
    size_t count = 0;
    bool comment = false;
    TRY(paper_spans(source, revision, t, span, &count, &comment));
    if (comment)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The replaced binding is the earliest written of width and height (paper_spans). */
    size_t first = SIZE_MAX;
    for (size_t k = 0; k < 2; ++k)
    {
        first = t->origins[k].length && t->origins[k].start < first ? t->origins[k].start : first;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (span[i].start <= first && first < span[i].start + span[i].length)
        {
            first = span[i].start;
        }
    }
    const size_t start = span[0].start;
    const size_t end = span[count - 1].start + span[count - 1].length;
    size_t used = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t from = i ? span[i - 1].start + span[i - 1].length : start;
        const size_t kept = span[i].start - from;
        if (kept > capacity - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_source_copy(source, revision, from, kept, bytes + used));
        used += kept;
        bool replaced = false;
        for (size_t k = 0; k < 2 && !replaced; ++k)
        {
            const litryn_authored_origin value = t->origins[k];
            static const size_t name_length[] = {5, 6}; /* `width`, `height` */
            if (value.length && span[i].start == first &&
                span[i].start + name_length[k] <= value.start &&
                value.start + value.length == span[i].start + span[i].length)
            {
                /* `width: 8in` becomes `size: a4`, the colon's spacing kept. */
                const size_t gap = value.start - span[i].start - name_length[k];
                const size_t length = strlen(name);
                if (4 + gap + length > capacity - used)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                memcpy(bytes + used, "size", 4);
                TRY(litryn_source_copy(source, revision, span[i].start + name_length[k], gap,
                                       bytes + used + 4));
                memcpy(bytes + used + 4 + gap, name, length);
                used += 4 + gap + length;
                replaced = true;
            }
        }
    }
    litryn_source_edit edit = {
        .start = start, .delete_length = end - start, .insert = bytes, .insert_length = used};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    *out = edit;
    return LITRYN_OK;
}

/* A paginate's `size:` from Properties (LANGUAGE §7): named paper `paper` (1 to 8, in
 * named_papers' order) replaces its own or is added; 0 removes it, its pages then the document's
 * paper. On a paginate writing `width:` or `height:` (which stand beside no `size:`) choosing a
 * paper replaces them in one edit (paper_replacement); removing the paper there changes
 * nothing. */
static litryn_result paper_size_edit(const litryn_publishing *p, const litryn_source *source,
                                     litryn_u64 revision, const litryn_publishing_sequence *t,
                                     unsigned paper, char *bytes, size_t capacity,
                                     litryn_source_edit *out)
{
    if (paper > NAMED_PAPERS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool sized = t->origins[LITRYN_PUBLISHING_SEQUENCE_WIDTH].length ||
                       t->origins[LITRYN_PUBLISHING_SEQUENCE_HEIGHT].length;
    if (sized)
    {
        if (!paper)
        {
            *out = (litryn_source_edit){0};
        }
        return paper ? paper_replacement(source, revision, t, named_papers[paper - 1].name, bytes,
                                         capacity, out)
                     : LITRYN_OK;
    }
    if (t->size_binding.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, t->size_binding.start, t->size_binding.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (litryn_publishing_reads_value(p, t->size_origin))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
    }
    if (!paper)
    {
        *out = (litryn_source_edit){0};
        if (!t->size_binding.length)
        {
            return LITRYN_OK;
        }
        litryn_authored_origin gone;
        TRY(litryn_publish_option_removal(source, revision, t->size_binding, &gone));
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
        *out = edit;
        return LITRYN_OK;
    }
    const char *name = named_papers[paper - 1].name;
    if (t->size_origin.length == strlen(name))
    {
        char written[16] = {0};
        for (size_t i = 0; i < t->size_origin.length; ++i)
        {
            TRY(litryn_publish_source_byte(source, revision, t->size_origin.start + i,
                                           &written[i]));
        }
        if (!strcmp(written, name))
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
    }
    return litryn_publish_field_edit(source, revision, t->whole, t->size_origin, "size", name,
                                     bytes, capacity, out);
}

litryn_result litryn_publishing_sequence_set(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision, const char *sequence,
                                             unsigned field, litryn_quantity_length value,
                                             unsigned columns, char *bytes, size_t capacity,
                                             litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !sequence ||
        field > LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6 || !bytes || !out ||
        /* A length's `columns` is its typed unit. */
        ((field < LITRYN_PUBLISHING_SEQUENCE_LENGTHS ||
          (field >= LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 2 &&
           field < LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6)) &&
         columns >= LITRYN_PUBLISHING_UNIT_COUNT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->sequences, sequence);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_sequence t = ((const litryn_publishing_sequence *)p->sequences.data)[at];
    if (t.whole.source_entry) /* Another file of the book's: edited there. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (field == LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6)
    {
        return paper_size_edit(p, source, revision, &t, columns, bytes, capacity, out);
    }
    if (field >= LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 2)
    {
        return bleed_edge_edit(p, source, revision, &t,
                               field - LITRYN_PUBLISHING_SEQUENCE_LENGTHS - 2, value, columns,
                               bytes, capacity, out);
    }
    if (field == LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 1)
    {
        /* `column-balance`: on writes it true, off removes it (false is the default). */
        if (columns > 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_publish_balance_edit(p, source, revision, t.whole, t.column_balance,
                                           t.balance_origin, t.balance_binding, columns != 0, bytes,
                                           capacity, out);
    }
    static const char *const names[] = {"width", "height", "", "", "", "", "gutter", "columns"};
    char spelling[64];
    bool equal = false;
    litryn_authored_origin origin;
    if (field == LITRYN_PUBLISHING_SEQUENCE_LENGTHS)
    {
        if (!columns || columns > LITRYN_PUBLISHING_COLUMNS_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        equal = columns == t.columns;
        t.columns = columns;
        snprintf(spelling, sizeof(spelling), "%u", columns);
        origin = t.columns_origin;
    }
    else
    {
        if (!litryn_quantity_is_valid(
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}) ||
            value.absolute.negative || value.em.numerator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        equal = same_length(value, t.lengths[field]);
        t.lengths[field] = value;
        origin = t.origins[field];
        TRY(litryn_form_length(
            spelling, sizeof(spelling), value, columns,
            litryn_form_unit(source, revision, origin.length ? origin : t.margin_origin, t.whole)));
    }
    litryn_quantity_length width;
    litryn_quantity_length height;
    if (!litryn_publish_sequence_body(&t, &width, &height))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (equal)
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    if (litryn_publishing_reads_value(p, origin))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    /* Width and height under `size:` are the paper's: change the paper in source. */
    if (field <= LITRYN_PUBLISHING_SEQUENCE_HEIGHT && t.size_origin.length)
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    if (field < LITRYN_PUBLISHING_MARGIN_TOP || field > LITRYN_PUBLISHING_MARGIN_LEFT)
    {
        return litryn_publish_field_edit(source, revision, t.whole, origin, names[field], spelling,
                                         bytes, capacity, out);
    }
    /* A margin edge: its entry in a `margin:` record, or a new entry there; no `margin:` gains
     * a record of that edge; one length becomes the record of all four with this edge changed. */
    static const char *const edges[] = {"top", "right", "bottom", "left"};
    const char *edge = edges[field - LITRYN_PUBLISHING_MARGIN_TOP];
    const bool compact = litryn_form_compact(source, revision, t.whole, false);
    if (!t.margin_origin.length)
    {
        char record[96];
        const int n = snprintf(record, sizeof(record), "(%s%s%s)", edge, litryn_form_colon(compact),
                               spelling);
        if (n < 0 || (size_t)n >= sizeof(record))
        {
            return LITRYN_ERROR_LIMIT;
        }
        return litryn_publish_field_edit(source, revision, t.whole, t.margin_origin, "margin",
                                         record, bytes, capacity, out);
    }
    if (t.margin_record)
    {
        /* The edge's own entry was checked above; the others are left as they are. */
        return litryn_publish_field_edit(source, revision, t.margin_origin, origin, edge, spelling,
                                         bytes, capacity, out);
    }
    if (litryn_publishing_reads_value(p, t.margin_origin))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    char record[160];
    size_t used = 0;
    char kept[64];
    TRY(origin_spelling(source, revision, t.margin_origin, kept, sizeof(kept)));
    for (size_t i = 0; i < 4; ++i)
    {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "%s%s%s", i ? litryn_form_comma(compact) : "(", edges[i],
                 litryn_form_colon(compact));
        /* The other edges keep the one length as it is written. */
        const bool changed = LITRYN_PUBLISHING_MARGIN_TOP + i == field;
        const int n = snprintf(record + used, sizeof(record) - used, "%s%s", prefix,
                               changed ? spelling : kept);
        if (n < 0 || (size_t)n >= sizeof(record) - used - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    record[used++] = ')';
    record[used] = 0;
    return litryn_publish_field_edit(source, revision, t.whole, t.margin_origin, "margin", record,
                                     bytes, capacity, out);
}

/* Where an argument list's options begin: after its positional subject and comma, if any.
 * `closing` reports a list that holds only the subject, so an insertion goes before `)`. */
/* Past one option of an argument list that starts at `cursor`: the next depth-0 `,` (consumed)
 * or `)`. */
static litryn_result past_option(litryn_parser_cursor *cursor, litryn_authored_origin list,
                                 size_t *at, bool *closing)
{
    size_t depth = 0;
    while (litryn_parser_peek(cursor, 0) >= 0 && cursor->position < list.start + list.length)
    {
        if (litryn_form_pass(cursor))
        {
            continue; /* A comma in a string or a comment parts nothing. */
        }
        const int byte = litryn_parser_peek(cursor, 0);
        if (depth == 0 && (byte == ',' || byte == ')'))
        {
            *closing = byte == ')';
            *at = cursor->position + (byte == ',' ? 1u : 0u);
            return LITRYN_OK;
        }
        depth = byte == '(' || byte == '['   ? depth + 1
                : byte == ')' || byte == ']' ? depth - 1
                                             : depth;
        litryn_parser_advance(cursor, 1);
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Where a new option of a declaration goes: after its subject and the `for:` that follows it, so
 * a style's selector stays beside its name. */
static litryn_result after_subject(const litryn_source *source, litryn_u64 revision,
                                   litryn_authored_origin list, size_t *at, bool *closing)
{
    litryn_parser_cursor cursor;
    TRY(litryn_parser_cursor_init(source, revision, &cursor));
    TRY(litryn_parser_cursor_seek(&cursor, list.start + 1));
    TRY(litryn_publish_frame_trivia(&cursor));
    for (bool subject = true;; subject = false)
    {
        litryn_parser_cursor name = cursor;
        for (int b = litryn_parser_peek(&name, 0);
             (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
             b == '-' || b == '_';
             b = litryn_parser_peek(&name, 0))
        {
            litryn_parser_advance(&name, 1);
        }
        const size_t length = name.position - cursor.position;
        unsigned char word[5] = {0};
        if (length && length <= 4)
        {
            TRY(litryn_source_copy(source, revision, cursor.position, length, word));
        }
        TRY(litryn_publish_frame_trivia(&name));
        /* A subject is a name or a value, such as a file's name in quotes. */
        const bool keyed = length && litryn_parser_peek(&name, 0) == ':';
        const bool declared = keyed && length == 3 && !memcmp(word, "for", 3);
        if ((keyed && !declared) || (!keyed && !subject) || litryn_parser_peek(&cursor, 0) == ')')
        {
            return LITRYN_OK; /* Options start here. */
        }
        TRY(past_option(&cursor, list, at, closing));
        if (*closing)
        {
            return LITRYN_OK;
        }
        TRY(litryn_parser_cursor_seek(&cursor, *at));
        TRY(litryn_publish_frame_trivia(&cursor));
    }
}

/* The place of a new option in a declaration's list, as compact or readable as `compact` says:
 * before `)` when the subject is all the list holds (litryn_form_option otherwise). */
litryn_result litryn_publish_next_option(const litryn_source *source, litryn_u64 revision,
                                         litryn_authored_origin list, bool compact,
                                         litryn_form_place *out)
{
    size_t at = list.start + 1;
    bool closing = false;
    if (list.length > 2)
    {
        TRY(after_subject(source, revision, list, &at, &closing));
    }
    *out = closing ? (litryn_form_place){.start = at, .before = litryn_form_comma(compact)}
                   : litryn_form_option(source, revision, list, at, compact);
    return LITRYN_OK;
}

/* `count` pieces of an insertion listed in `out`; how many. */
static size_t pieces(const char **out, const char *const *list, size_t count)
{
    memcpy(out, list, count * sizeof(*list));
    return count;
}

/* *at moved past the spaces and line endings there, *lines whether a line ends among them. */
static litryn_result blank_run(const litryn_source *source, litryn_u64 revision, size_t *at,
                               bool *lines)
{
    const size_t end = litryn_source_length(source);
    for (char byte; *at < end; ++*at)
    {
        TRY(litryn_source_copy(source, revision, *at, 1, &byte));
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            break;
        }
        *lines |= byte == '\n' || byte == '\r';
    }
    return LITRYN_OK;
}

/* The comma after the option at `binding` of an argument list or a record, SIZE_MAX for the last's.
 * Refuses an option not followed by `,` or `)`. */
static litryn_result comma_after(const litryn_source *source, litryn_u64 revision,
                                 litryn_authored_origin list, litryn_authored_origin binding,
                                 size_t *comma)
{
    litryn_parser_cursor cursor;
    TRY(litryn_parser_cursor_init(source, revision, &cursor));
    TRY(litryn_parser_cursor_seek(&cursor, binding.start + binding.length));
    TRY(litryn_publish_frame_trivia(&cursor));
    const size_t end = list.start + list.length - 1;
    const bool follows = cursor.position < end && litryn_parser_peek(&cursor, 0) == ',';
    *comma = follows ? cursor.position : SIZE_MAX;
    return follows || cursor.position == end ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The comma before it with blanks alone between them, SIZE_MAX without one. */
static litryn_result comma_before(const litryn_source *source, litryn_u64 revision,
                                  litryn_authored_origin list, litryn_authored_origin binding,
                                  size_t *comma)
{
    unsigned char held[64];
    const size_t span =
        binding.start - list.start < sizeof(held) ? binding.start - list.start : sizeof(held);
    TRY(litryn_source_copy(source, revision, binding.start - span, span, held));
    size_t i = span;
    while (i && (held[i - 1] == ' ' || held[i - 1] == '\t' || held[i - 1] == '\r' ||
                 held[i - 1] == '\n'))
    {
        --i;
    }
    *comma = i && held[i - 1] == ',' ? binding.start - span + i - 1 : SIZE_MAX;
    return LITRYN_OK;
}

litryn_result litryn_publishing_record_plan(
    const litryn_source *source, litryn_u64 revision, litryn_authored_origin owner,
    litryn_authored_origin record, const litryn_authored_origin *values,
    const litryn_authored_origin *bindings, size_t fields, unsigned specified, size_t field,
    bool inherit, bool quoted, const char *record_name, const char *name, const char *spelling,
    char *bytes, size_t capacity, litryn_publishing_style_plan *out)
{
    /* Without a record name the record is a declaration's own argument list (a flat
     * style): a new option follows the subject, and the comma that leaves with an option stands
     * after it or else before it, since other classes share the list. */
    const bool flat = !record_name;
    if (!source || revision != litryn_source_revision(source) || !values || !bindings || !fields ||
        fields > 32 || field >= fields || !name || !spelling || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_style_plan plan = {0};
    if (inherit && !(specified & (1u << field)))
    {
        *out = plan;
        return LITRYN_OK;
    }
    /* What the edit inserts, in pieces written into `bytes` once the plan stands, however long:
     * the caller's room for it, untouched by a refusal. */
    const char *encoded[9] = {0};
    litryn_form_place place = {.before = "", .after = ""};
    const bool compact = litryn_form_compact(source, revision, record.length ? record : owner,
                                             litryn_form_compact(source, revision, owner, false));
    size_t encoded_length = 0;
    litryn_source_edit edit = {0};
    bool drop_list = false; /* A declaration's last option goes with its parentheses. */
    if (specified & (1u << field))
    {
        const litryn_authored_origin origin = inherit ? bindings[field] : values[field];
        comment_scan scan = {0};
        if (quoted)
        {
            if (inherit)
            {
                const litryn_authored_origin value = values[field];
                TRY(litryn_source_visit(source, revision, origin.start, value.start - origin.start,
                                        litryn_publish_scan_comment, &scan));
                scan.previous = false;
                TRY(litryn_source_visit(source, revision, value.start + value.length,
                                        origin.start + origin.length - value.start - value.length,
                                        litryn_publish_scan_comment, &scan));
            }
        }
        else
        {
            TRY(litryn_source_visit(source, revision, origin.start, origin.length,
                                    litryn_publish_scan_comment, &scan));
        }
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        edit.start = origin.start;
        edit.delete_length = origin.length;
        if (inherit)
        {
            /* Keep every gap/comment; remove only the selected binding and one
             * actual comma. A sole field becomes the grammar's empty Record. */
            size_t comma;
            TRY(comma_after(source, revision, record, origin, &comma));
            if (flat && comma == SIZE_MAX)
            {
                TRY(comma_before(source, revision, record, origin, &comma));
            }
            /* A field this caller does not own, such as a composer, can sit beside it. */
            size_t after = 0;
            if (specified == (1u << field) && record.length >= 2)
            {
                /* The record read a window at a time, however long, each window holding one byte
                 * past its last so a comment's `--` is seen across windows. */
                unsigned char held[4096];
                bool others = false;
                bool remark = false;
                bool comment = false;
                for (size_t base = 1; base + 1 < record.length;)
                {
                    const size_t left = record.length - 1 - base;
                    const size_t n = left < sizeof(held) - 1 ? left : sizeof(held) - 1;
                    TRY(litryn_source_copy(source, revision, record.start + base, n + 1, held));
                    for (size_t k = 0; k < n; ++k)
                    {
                        const size_t at = record.start + base + k;
                        const bool dashes = held[k] == '-' && held[k + 1] == '-';
                        comment |= dashes;
                        remark = held[k] == '\n' || held[k] == '\r' ? false
                                 : !remark && dashes                ? true
                                                                    : remark;
                        if (!remark && (at < origin.start || at >= origin.start + origin.length) &&
                            ((held[k] >= 'a' && held[k] <= 'z') ||
                             (held[k] >= 'A' && held[k] <= 'Z')))
                        {
                            others = true;
                        }
                        if (others && !after && at >= origin.start + origin.length &&
                            held[k] == ',')
                        {
                            after = at;
                        }
                    }
                    base += n;
                }
                if (!others && flat)
                {
                    /* A list left empty goes whole, `\\block(hyphenate: false){…}` becoming
                     * `\\block{…}`. A comment in it would go with it, so that refuses. */
                    if (comment)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    drop_list = true;
                    comma = SIZE_MAX;
                }
                else if (!others)
                {
                    encoded_length = 0; /* The record becomes the empty record (). */
                }
                else if (after && !flat)
                {
                    /* A flat list's comma stands beside the option: the first after it here may
                     * stand inside a later option's record (`composer: line, fill: (r: 1, g: 2,
                     * b: 3)`). */
                    comma = after;
                }
            }
            else if (specified == (1u << field))
            {
                encoded_length = 0;
            }
            if (comma == SIZE_MAX && !flat)
            {
                for (size_t i = 0; i < fields; ++i)
                {
                    size_t previous = SIZE_MAX;
                    if (specified & (1u << i))
                    {
                        TRY(comma_after(source, revision, record, bindings[i], &previous));
                    }
                    if (previous < origin.start && (comma == SIZE_MAX || previous > comma))
                    {
                        comma = previous;
                    }
                }
            }
            if (comma != SIZE_MAX)
            {
                size_t width = 1;
                size_t run = comma + 1; /* The end of the blanks after the comma. */
                bool lines = false;
                TRY(blank_run(source, revision, &run, &lines));
                size_t indent = 0;
                size_t option_end = origin.start + origin.length;
                bool apart = false;
                bool own = false; /* The option starts its line, and its comma ends it. */
                TRY(litryn_form_indent_width(source, revision, origin.start, &indent, &own));
                TRY(blank_run(source, revision, &option_end, &apart));
                /* An option's own lines go with it, and with the last one the comma before it. */
                if ((comma == option_end && own && lines && !apart) ||
                    (comma < origin.start && run == origin.start))
                {
                    width = run - comma;
                }
                else if (flat && comma > origin.start && origin.start > 0)
                {
                    /* `, name: value, ` loses one of its two spaces with the option, and a
                     * first option `(name: value, ` the space after its comma. */
                    unsigned char around[2];
                    TRY(litryn_source_copy(source, revision, origin.start - 1, 1, around));
                    TRY(litryn_source_copy(source, revision, comma + 1, 1, around + 1));
                    width = (around[0] == ' ' || around[0] == '(') && around[1] == ' ' ? 2 : 1;
                }
                plan.edits[plan.count++] =
                    (litryn_source_edit){.start = comma, .delete_length = width};
            }
        }
        else
        {
            encoded[0] = spelling;
            encoded_length = 1;
        }
    }
    else
    {
        size_t count;
        const char *const colon = litryn_form_colon(compact);
        if (flat)
        {
            TRY(litryn_publish_next_option(source, revision, record, compact, &place));
            /* Before comments alone it needs no comma, only what stands between. */
            litryn_parser_cursor cursor;
            TRY(litryn_parser_cursor_init(source, revision, &cursor));
            TRY(litryn_parser_cursor_seek(&cursor, place.start));
            TRY(litryn_publish_frame_trivia(&cursor));
            if (litryn_parser_peek(&cursor, 0) == ')')
            {
                memmove(place.after, place.after + (place.after[0] == ','),
                        sizeof(place.after) - 1);
            }
            edit.start = place.start;
            const char *const added[] = {place.before, name, colon, spelling, place.after};
            count = pieces(encoded, added, 5);
        }
        else if (!record.length)
        {
            /* A new record goes first, but after a subject the declaration writes first. */
            TRY(litryn_publish_next_option(source, revision, owner, compact, &place));
            edit.start = place.start;
            const char *const added[] = {place.before, record_name, colon, "(",        name,
                                         colon,        spelling,    ")",   place.after};
            count = pieces(encoded, added, 9);
        }
        else
        {
            place = litryn_form_option(source, revision, record, record.start + 1, compact);
            litryn_parser_cursor cursor;
            TRY(litryn_parser_cursor_init(source, revision, &cursor));
            TRY(litryn_parser_cursor_seek(&cursor, record.start + 1));
            TRY(litryn_publish_frame_trivia(&cursor));
            if (litryn_parser_peek(&cursor, 0) == ')')
            {
                /* The empty record (): the field becomes its only member. */
                edit.start = cursor.position;
                const char *const alone[] = {name, colon, spelling};
                count = pieces(encoded, alone, 3);
            }
            else
            {
                edit.start = place.start;
                const char *const first[] = {name, colon, spelling, place.after};
                count = pieces(encoded, first, 4);
            }
        }
        encoded_length = count;
    }
    /* The pieces' bytes within the caller's room. */
    size_t inserted = 0;
    for (size_t i = 0; i < encoded_length; ++i)
    {
        const size_t n = strlen(encoded[i]);
        if (n > capacity - inserted)
        {
            return LITRYN_ERROR_LIMIT;
        }
        inserted += n;
    }
    if (drop_list)
    {
        edit.start = record.start;
        edit.delete_length = record.length;
        encoded_length = 0;
        inserted = 0;
    }
    edit.insert = inserted ? bytes : NULL;
    edit.insert_length = inserted;
    plan.edits[plan.count++] = edit;
    if (plan.count == 2 && plan.edits[0].start > plan.edits[1].start)
    {
        const litryn_source_edit swap = plan.edits[0];
        plan.edits[0] = plan.edits[1];
        plan.edits[1] = swap;
    }
    TRY(litryn_publish_mutation_size(source, plan.edits, plan.count));
    for (size_t i = 0, at = 0; i < encoded_length; ++i)
    {
        const size_t n = strlen(encoded[i]);
        memcpy(bytes + at, encoded[i], n);
        at += n;
    }
    inserted = compact ? litryn_form_tight(bytes, inserted) : inserted;
    for (size_t i = 0; i < plan.count; ++i)
    {
        plan.edits[i].insert_length = plan.edits[i].insert ? inserted : 0;
    }
    *out = plan;
    return LITRYN_OK;
}

/* The paragraph fields by name, in LITRYN_PUBLISHING_* order (LANGUAGE §6). */
static const char *const paragraph_field_names[] = {"leading",
                                                    "space-before",
                                                    "space-after",
                                                    "break-before",
                                                    "keep-with-next",
                                                    "orphans",
                                                    "widows",
                                                    "start-indent",
                                                    "tab-size",
                                                    "tab-stops",
                                                    "drop-cap",
                                                    "drop-cap-letters",
                                                    "drop-cap-style",
                                                    "first-indent",
                                                    "end-indent",
                                                    "split",
                                                    "split-gutter",
                                                    "span",
                                                    "first-line-style",
                                                    "baseline-grid-align",
                                                    "marker",
                                                    "marker-gap",
                                                    "hyphenate-min-word",
                                                    "hyphenate-min-before",
                                                    "hyphenate-min-after",
                                                    "hyphenate-limit",
                                                    "hyphenate-capitalized",
                                                    "hyphenate-zone",
                                                    "keep-together",
                                                    "indent-next",
                                                    "balance-lines",
                                                    "hyphenate-across"};
_Static_assert(sizeof(paragraph_field_names) / sizeof(*paragraph_field_names) ==
                   LITRYN_PUBLISHING_PARAGRAPH_FIELDS,
               "one name per paragraph field");

const char *litryn_publishing_paragraph_field_name(litryn_publishing_paragraph_field field)
{
    return field >= LITRYN_PUBLISHING_LEADING && field < LITRYN_PUBLISHING_PARAGRAPH_FIELDS
               ? paragraph_field_names[field]
               : NULL;
}

/* Whether the field's length is written as a length: the leading and spaces, the indents, a
 * split's gutter and a hyphenation zone. */
static bool paragraph_length_field(litryn_publishing_paragraph_field field)
{
    return field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS || field == LITRYN_PUBLISHING_START_INDENT ||
           field == LITRYN_PUBLISHING_FIRST_INDENT || field == LITRYN_PUBLISHING_END_INDENT ||
           field == LITRYN_PUBLISHING_SPLIT_GUTTER || field == LITRYN_PUBLISHING_HYPHENATE_ZONE;
}

litryn_result litryn_publishing_first_line_spelling(const litryn_publishing *p, const char *named,
                                                    litryn_spelling *spelling)
{
    const size_t at = p && named ? find(&p->styles, named) : SIZE_MAX;
    if (!spelling || at == SIZE_MAX ||
        !litryn_publish_first_line_admits(p->styles.data, p->styles.length, at))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_spelling_add(spelling, named);
}

litryn_result litryn_publishing_paragraph_spelling(const litryn_publishing *p,
                                                   litryn_publishing_paragraph_field field,
                                                   litryn_quantity_length value, unsigned choice,
                                                   char spelling[64])
{
    if (!p || !spelling || field < LITRYN_PUBLISHING_LEADING ||
        field >= LITRYN_PUBLISHING_PARAGRAPH_FIELDS ||
        field == LITRYN_PUBLISHING_TAB_STOPS ||        /* A list: written in Source. */
        field == LITRYN_PUBLISHING_DROP_CAP_STYLE ||   /* A style's name: written in Source. */
        field == LITRYN_PUBLISHING_FIRST_LINE_STYLE || /* A style's name, checked as named. */
        field == LITRYN_PUBLISHING_MARKER ||           /* Written from the Outline. */
        field == LITRYN_PUBLISHING_MARKER_GAP ||
        (field == LITRYN_PUBLISHING_DROP_CAP && (choice < 1 || choice > 10)) ||
        (field == LITRYN_PUBLISHING_DROP_CAP_LETTERS && (choice < 1 || choice > 8)) ||
        (field == LITRYN_PUBLISHING_SPLIT &&
         (choice < 1 || choice > LITRYN_PUBLISHING_COLUMNS_MAX)) ||
        (field == LITRYN_PUBLISHING_SPAN && choice > LITRYN_PUBLISHING_COLUMNS_MAX) ||
        /* A side break needs pages with sides (LANGUAGE §4 rule 7). */
        (field == LITRYN_PUBLISHING_BREAK_BEFORE &&
         (choice >= PARAGRAPH_BREAKS || (choice >= 4 && !p->binding))) ||
        ((field == LITRYN_PUBLISHING_BASELINE_GRID_ALIGN ||
          field == LITRYN_PUBLISHING_KEEP_TOGETHER || field == LITRYN_PUBLISHING_INDENT_NEXT ||
          field == LITRYN_PUBLISHING_BALANCE_LINES ||
          field == LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED) &&
         choice > 1) ||
        (field == LITRYN_PUBLISHING_HYPHENATE_ACROSS && choice >= HYPHENATE_ACROSS_VALUES) ||
        (field >= LITRYN_PUBLISHING_ORPHANS && field < LITRYN_PUBLISHING_DROP_CAP && choice > 8) ||
        /* Hyphenation's word rules (LANGUAGE §6): counts, and capitals as a Boolean (a zone is
         * a length, below). Keep-with-next is any count of lines. */
        (field == LITRYN_PUBLISHING_HYPHENATE_MIN_WORD && (choice < 1 || choice > 32)) ||
        ((field == LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE ||
          field == LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER) &&
         (choice < 1 || choice > 16)) ||
        ((field == LITRYN_PUBLISHING_HYPHENATE_LIMIT ||
          field == LITRYN_PUBLISHING_KEEP_WITH_NEXT) &&
         choice > UINT32_MAX))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (paragraph_length_field(field))
    {
        /* Indents (LANGUAGE §4), a split's gutter and a hyphenation zone are lengths too, the
         * first indent signed; a length's choice is its unit. */
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = value};
        if (value.em.numerator)
        {
            if (field != LITRYN_PUBLISHING_LEADING || choice != LITRYN_PUBLISHING_UNIT_DERIVED ||
                value.absolute.numerator || value.em.negative || !litryn_quantity_is_valid(q))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const int n = litryn_publish_exact_number(spelling, 64, value.em, "em", 1);
            return n < 0 || n >= 64 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        }
        if (!litryn_quantity_is_valid(q) || choice >= LITRYN_PUBLISHING_UNIT_COUNT ||
            (value.absolute.negative && field != LITRYN_PUBLISHING_FIRST_INDENT) ||
            (field == LITRYN_PUBLISHING_LEADING && !value.absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (paragraph_length_field(field))
    {
        return litryn_form_length(spelling, 64, value, choice, LITRYN_PUBLISHING_UNIT_DERIVED);
    }
    const int written =
        field == LITRYN_PUBLISHING_BREAK_BEFORE
            ? snprintf(spelling, 64, "%s", paragraph_break_names[choice])
        : field == LITRYN_PUBLISHING_HYPHENATE_ACROSS
            ? snprintf(spelling, 64, "%s", hyphenate_across_names[choice])
        : field == LITRYN_PUBLISHING_BASELINE_GRID_ALIGN ||
                field == LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED ||
                field == LITRYN_PUBLISHING_KEEP_TOGETHER ||
                field == LITRYN_PUBLISHING_INDENT_NEXT || field == LITRYN_PUBLISHING_BALANCE_LINES
            ? snprintf(spelling, 64, "%s", choice ? "true" : "false")
        : field == LITRYN_PUBLISHING_SPAN && !choice ? snprintf(spelling, 64, "all")
        : (field == LITRYN_PUBLISHING_SPAN || field == LITRYN_PUBLISHING_SPLIT) && choice == 1
            ? snprintf(spelling, 64, "none")
            : snprintf(spelling, 64, "%u", choice);
    return written < 0 || written >= 64 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

litryn_result litryn_publishing_style_paragraph(const litryn_publishing *p,
                                                const litryn_source *source, litryn_source_id id,
                                                litryn_u64 revision, const char *style_id,
                                                litryn_publishing_paragraph_field field,
                                                bool inherit, litryn_quantity_length value,
                                                unsigned choice, char *bytes, size_t capacity,
                                                litryn_publishing_style_plan *out)
{
    char spelling[64] = {0};
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !style_id || !bytes || !out ||
        field < LITRYN_PUBLISHING_LEADING || field >= LITRYN_PUBLISHING_PARAGRAPH_FIELDS ||
        field == LITRYN_PUBLISHING_TAB_STOPS ||        /* A list: written in Source. */
        field == LITRYN_PUBLISHING_DROP_CAP_STYLE ||   /* A style's name: written in Source. */
        field == LITRYN_PUBLISHING_FIRST_LINE_STYLE || /* litryn_publishing_style_first_line. */
        (!inherit &&
         litryn_publishing_paragraph_spelling(p, field, value, choice, spelling) != LITRYN_OK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->styles, style_id);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *style = &((const litryn_publishing_style *)p->styles.data)[at];
    if (style->library || style->whole.source_entry) /* Or another file of the book's. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Edit it in the library's own source. */
    }
    const bool present = (style->paragraph.specified & (1u << field)) != 0;
    bool same = inherit && !present;
    const litryn_quantity_length *held =
        field < LITRYN_PUBLISHING_PARAGRAPH_LENGTHS ? &style->paragraph.lengths[field]
        : field == LITRYN_PUBLISHING_START_INDENT   ? &style->paragraph.start_indent
        : field == LITRYN_PUBLISHING_FIRST_INDENT   ? &style->paragraph.first_indent
        : field == LITRYN_PUBLISHING_END_INDENT     ? &style->paragraph.end_indent
        : field == LITRYN_PUBLISHING_SPLIT_GUTTER   ? &style->paragraph.split_gutter
        : field == LITRYN_PUBLISHING_HYPHENATE_ZONE ? &style->paragraph.hyphenate_zone
                                                    : NULL;
    if (!inherit && held && present)
    {
        TRY(litryn_quantity_equal(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value},
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = *held}, &same));
    }
    else if (!inherit && present)
    {
        same =
            field == LITRYN_PUBLISHING_BREAK_BEFORE     ? style->paragraph.break_before == choice
            : field == LITRYN_PUBLISHING_KEEP_WITH_NEXT ? style->paragraph.keep_with_next == choice
            : field == LITRYN_PUBLISHING_BASELINE_GRID_ALIGN
                ? style->paragraph.baseline_grid_align == (choice != 0)
            : field == LITRYN_PUBLISHING_KEEP_TOGETHER
                ? style->paragraph.keep_together == (choice != 0)
            : field == LITRYN_PUBLISHING_INDENT_NEXT ? style->paragraph.indent_next == (choice != 0)
            : field == LITRYN_PUBLISHING_BALANCE_LINES
                ? style->paragraph.balance_lines == (choice != 0)
            : field == LITRYN_PUBLISHING_HYPHENATE_ACROSS
                ? style->paragraph.hyphenate_across == choice
            : field == LITRYN_PUBLISHING_ORPHANS  ? style->paragraph.orphans == choice
            : field == LITRYN_PUBLISHING_DROP_CAP ? style->paragraph.drop_cap == choice
            : field == LITRYN_PUBLISHING_DROP_CAP_LETTERS
                ? style->paragraph.drop_cap_letters == choice
            : field == LITRYN_PUBLISHING_SPLIT ? style->paragraph.split == (choice > 1 ? choice : 0)
            : field == LITRYN_PUBLISHING_HYPHENATE_MIN_WORD
                ? style->paragraph.hyphenate_min_word == choice
            : field == LITRYN_PUBLISHING_HYPHENATE_MIN_BEFORE
                ? style->paragraph.hyphenate_min_before == choice
            : field == LITRYN_PUBLISHING_HYPHENATE_MIN_AFTER
                ? style->paragraph.hyphenate_min_after == choice
            : field == LITRYN_PUBLISHING_HYPHENATE_LIMIT
                ? style->paragraph.hyphenate_limit == choice
            : field == LITRYN_PUBLISHING_HYPHENATE_CAPITALIZED
                ? style->paragraph.hyphenate_capitals_whole == (choice == 0)
            : field == LITRYN_PUBLISHING_SPAN
                ? style->paragraph.span == (!choice      ? LITRYN_PUBLISHING_SPAN_ALL
                                            : choice > 1 ? choice
                                                         : 0)
                : style->paragraph.widows == choice;
    }
    litryn_publishing_style_plan plan = {0};
    if (same)
    {
        *out = plan;
        return LITRYN_OK;
    }
    if (litryn_publishing_reads_value(p, style->paragraph_values[field]))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    return litryn_publishing_record_plan(
        source, revision, style->whole, style->paragraph_record, style->paragraph_values,
        style->paragraph_bindings, LITRYN_PUBLISHING_PARAGRAPH_FIELDS, style->paragraph.specified,
        (size_t)field, inherit, false, NULL, paragraph_field_names[field], spelling, bytes,
        capacity, out);
}

litryn_result litryn_publishing_style_first_line(const litryn_publishing *p,
                                                 const litryn_source *source, litryn_source_id id,
                                                 litryn_u64 revision, const char *style_id,
                                                 const char *named, char *bytes, size_t capacity,
                                                 litryn_publishing_style_plan *out)
{
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !style_id || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->styles, style_id);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *styles = p->styles.data;
    const litryn_publishing_style *style = &styles[at];
    const size_t chosen = named ? find(&p->styles, named) : SIZE_MAX;
    /* Edit a library's style in its own source; name only a style the line can take. */
    if (style->library || style->whole.source_entry ||
        (named && (chosen == SIZE_MAX ||
                   !litryn_publish_first_line_admits(styles, p->styles.length, chosen))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned field = LITRYN_PUBLISHING_FIRST_LINE_STYLE;
    const bool present = (style->paragraph.specified & (1u << field)) != 0;
    litryn_publishing_style_plan plan = {0};
    if (named ? present && style->paragraph.first_line_style &&
                    !strcmp(style->paragraph.first_line_style, named)
              : !present)
    {
        *out = plan;
        return LITRYN_OK;
    }
    if (litryn_publishing_reads_value(p, style->paragraph_values[field]))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    return litryn_publishing_record_plan(
        source, revision, style->whole, style->paragraph_record, style->paragraph_values,
        style->paragraph_bindings, LITRYN_PUBLISHING_PARAGRAPH_FIELDS, style->paragraph.specified,
        (size_t)field, !named, false, NULL, paragraph_field_names[field], named ? named : "", bytes,
        capacity, out);
}

/* `font-features`' list as source writes it, `["zero", "-calt"]`, appended when it is one: its
 * features sorted are checked in room taken past the spelling's end, a feature of at least five
 * bytes listed (`"a", `) holding at most five there. */
static litryn_result features_spelling(litryn_spelling *spelling, const unsigned char *text,
                                       size_t length)
{
    const size_t at = spelling->length;
    char *room = NULL;
    size_t listed = 0;
    bool owned = false;
    litryn_result r = litryn_spelling_extend(spelling, length, &room);
    r = r != LITRYN_OK ? r
        : litryn_presentation_features_spelling(text, length, (unsigned char *)room, &listed,
                                                &owned)
            ? LITRYN_OK
            : LITRYN_ERROR_INVALID_ARGUMENT;
    litryn_spelling_cut(spelling, at);
    return r == LITRYN_OK ? litryn_spelling_append(spelling, text, length) : r;
}

/* The value's spelling as the property writes it, appended. */
static litryn_result property_spelling(litryn_publishing_property_change change,
                                       litryn_spelling *spelling)
{
    if (change.inherit || change.field < LITRYN_PRESENTATION_FAMILY ||
        change.field >= LITRYN_PRESENTATION_PROPERTY_COUNT ||
        change.unit >= LITRYN_PUBLISHING_UNIT_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (change.field == LITRYN_PRESENTATION_SIZE)
    {
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = change.size};
        if (!litryn_quantity_is_valid(q) || change.size.absolute.negative ||
            !change.size.absolute.numerator || change.size.em.numerator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        char size[128];
        TRY(litryn_form_length(size, sizeof(size), change.size, change.unit,
                               LITRYN_PUBLISHING_UNIT_DERIVED));
        return litryn_spelling_add(spelling, size);
    }
    else if ((change.field == LITRYN_PRESENTATION_COLOR && change.length) ||
             change.field == LITRYN_PRESENTATION_TEXT_STROKE)
    {
        /* Source paint and text stroke spellings both exclude Booleans. */
        if (!text_line_spelling(change.text, change.length) ||
            (change.length == 4 && !memcmp(change.text, "true", 4)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    else if (change.field == LITRYN_PRESENTATION_COLOR)
    {
        const litryn_u64 rgb = change.size.absolute.numerator;
        if (rgb > UINT64_C(0xffffff))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        char record[64];
        snprintf(record, sizeof(record), "(r:%u,g:%u,b:%u)", (unsigned)(rgb >> 16),
                 (unsigned)((rgb >> 8) & 255u), (unsigned)(rgb & 255u));
        return litryn_spelling_add(spelling, record);
    }
    else if (change.field == LITRYN_PRESENTATION_STRONG && change.length)
    {
        /* A weight spelled, a whole number from 1 to 1000 (LANGUAGE §6). */
        unsigned weight = 0;
        for (size_t k = 0; k < change.length; ++k)
        {
            const unsigned char digit = change.text[k];
            if (digit < '0' || digit > '9' || (!k && digit == '0') || k > 3)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            weight = weight * 10 + (unsigned)(digit - '0');
        }
        if (!weight || weight > 1000)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        char number[16];
        (void)snprintf(number, sizeof(number), "%u", weight);
        return litryn_spelling_add(spelling, number);
    }
    else if (change.field == LITRYN_PRESENTATION_STRONG)
    {
        return litryn_spelling_add(spelling, change.boolean ? "700" : "400");
    }
    else if (change.field == LITRYN_PRESENTATION_EMPHASIS && change.length)
    {
        /* `italic: toggle` (LANGUAGE §6); true and false travel as a Boolean. */
        if (change.length != 6 || memcmp(change.text, "toggle", 6))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_add(spelling, "toggle");
    }
    else if (change.field == LITRYN_PRESENTATION_STRIKE ||
             ((change.field == LITRYN_PRESENTATION_UNDERLINE ||
               change.field == LITRYN_PRESENTATION_OVERLINE) &&
              change.length))
    {
        /* Strike takes its spelling even for Booleans. Underline and overline
         * carry Booleans separately and spell names and records. */
        if (!text_line_spelling(change.text, change.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    else if (change.field == LITRYN_PRESENTATION_EMPHASIS)
    {
        return litryn_spelling_add(spelling, change.boolean ? "true" : "false");
    }
    else if (change.field == LITRYN_PRESENTATION_UNDERLINE ||
             change.field == LITRYN_PRESENTATION_OVERLINE)
    {
        return litryn_spelling_add(spelling, change.boolean ? "true" : "none");
    }
    else if (change.field == LITRYN_PRESENTATION_OVERPRINT)
    {
        /* `none`, `fill`, `stroke` or `both` (LANGUAGE §5). */
        static const char *const words[] = {"none", "fill", "stroke", "both"};
        bool known = false;
        for (size_t i = 0; i < 4 && !known; ++i)
        {
            known = strlen(words[i]) == change.length && change.text &&
                    !memcmp(change.text, words[i], change.length);
        }
        if (!known)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    else if (change.field == LITRYN_PRESENTATION_TRACKING)
    {
        /* Fixed letter spacing (LANGUAGE §6), spelled as source writes it: `0.05em`. */
        if (!tracking_spelling(change.text, change.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    else if (change.field >= LITRYN_PRESENTATION_BASELINE_SHIFT &&
             change.field <= LITRYN_PRESENTATION_FONT_WIDTH)
    {
        /* A character transform or a font width (LANGUAGE §6), spelled as source writes it:
         * `2pt`, `80%`, `12deg`, `87.5%`. */
        if (!transform_spelling(change.field, change.text, change.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    else if (change.field == LITRYN_PRESENTATION_FEATURES)
    {
        /* The other OpenType features (LANGUAGE §6) as source writes them, `["zero",
         * "-calt"]`; a tag another property sets is refused, as source refuses it. */
        return features_spelling(spelling, change.text, change.length);
    }
    else if (change.field >= LITRYN_PRESENTATION_CAPS &&
             change.field != LITRYN_PRESENTATION_MATH_FONT)
    {
        /* An OpenType property (LANGUAGE §6), spelled as source writes it. */
        if (!opentype_spelling(change.field, change.text, change.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return litryn_spelling_append(spelling, change.text, change.length);
    }
    /* A family or a language, quoted; a `font-family` list of several a list of them. */
    const bool families = change.field == LITRYN_PRESENTATION_FAMILY;
    const bool language = change.field == LITRYN_PRESENTATION_LANGUAGE;
    if (!change.length || !change.text ||
        !(families ? litryn_presentation_family_list(change.text, change.length, NULL)
                   : litryn_presentation_valid_text(change.text, change.length, true, NULL)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool list =
        families && memchr(change.text, LITRYN_FONT_FAMILY_SEPARATOR, change.length) != NULL;
    litryn_result r =
        list ? litryn_spelling_add(spelling, "[\"") : litryn_spelling_add(spelling, "\"");
    const size_t tag = spelling->length;
    size_t from = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= change.length; ++i)
    {
        const unsigned char c = i < change.length ? change.text[i] : 0;
        const char *const replaced = i == change.length                          ? ""
                                     : list && c == LITRYN_FONT_FAMILY_SEPARATOR ? "\", \""
                                     : c == '"'                                  ? "\\\""
                                     : c == '\\'                                 ? "\\\\"
                                                                                 : NULL;
        if (replaced)
        {
            r = litryn_spelling_append(spelling, change.text + from, i - from);
            r = r == LITRYN_OK ? litryn_spelling_add(spelling, replaced) : r;
            from = i + 1;
        }
    }
    /* A language is a tag (LANGUAGE §6), its letters lower-cased as written; one with a byte
     * escaped is none. */
    if (r == LITRYN_OK && language &&
        (spelling->length - tag != change.length ||
         !litryn_presentation_language((unsigned char *)spelling->bytes + tag, change.length)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return r == LITRYN_OK ? litryn_spelling_add(spelling, list ? "\"]" : "\"") : r;
}

litryn_result litryn_publishing_property_spelling(litryn_publishing_property_change change,
                                                  litryn_spelling *spelling)
{
    if (!spelling)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = spelling->length;
    const litryn_result r = property_spelling(change, spelling);
    if (r != LITRYN_OK)
    {
        litryn_spelling_cut(spelling, length);
    }
    return r;
}

litryn_result litryn_publishing_style_property(const litryn_publishing *p,
                                               const litryn_source *source, litryn_source_id id,
                                               litryn_u64 revision, const char *style_id,
                                               litryn_publishing_property_change change,
                                               char *bytes, size_t capacity,
                                               litryn_publishing_style_plan *out)
{
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !style_id || !bytes || !out ||
        change.field < LITRYN_PRESENTATION_FAMILY ||
        change.field >= LITRYN_PRESENTATION_PROPERTY_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->styles, style_id);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *style = &((const litryn_publishing_style *)p->styles.data)[at];
    if (style->library || style->whole.source_entry) /* Or another file of the book's. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Edit it in the library's own source. */
    }
    /* The registry names each text property in presentation order (LANGUAGE §6). */
    const char *property = litryn_property_name(LITRYN_PROPERTY_TEXT, (size_t)change.field);
    if (!property)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling spelling;
    litryn_spelling previous;
    litryn_spelling_init(&spelling, p->allocator);
    litryn_spelling_init(&previous, p->allocator);
    litryn_result r =
        change.inherit ? LITRYN_OK : litryn_publishing_property_spelling(change, &spelling);
    /* Exact canonical spelling is a no-op. No script or context-dependent value is evaluated
     * merely to edit a declaration. */
    const litryn_authored_origin value = style->property_values[change.field];
    bool same = false;
    if (r == LITRYN_OK && !change.inherit && (style->property_specified & (1u << change.field)) &&
        value.length == spelling.length)
    {
        char *written = NULL;
        r = litryn_spelling_extend(&previous, value.length, &written);
        r = r == LITRYN_OK
                ? litryn_source_copy(source, revision, value.start, value.length, written)
                : r;
        same = r == LITRYN_OK && !memcmp(written, spelling.bytes, value.length);
    }
    if (r == LITRYN_OK && same)
    {
        *out = (litryn_publishing_style_plan){0};
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_record_plan(
            source, revision, style->whole, style->property_record, style->property_values,
            style->property_bindings, LITRYN_PRESENTATION_PROPERTY_COUNT, style->property_specified,
            (size_t)change.field, change.inherit,
            (style->property_strings & (1u << change.field)) != 0, NULL, property, spelling.bytes,
            bytes, capacity, out);
    }
    litryn_spelling_destroy(&previous);
    litryn_spelling_destroy(&spelling);
    return r;
}

/* A frame's lengths `fields` changes as a drag or a key writes them (litryn_form_settle), each in
 * its option's unit. Its y settles as it is written: with `grow: up` that is its bottom edge. */
static litryn_result settle_frame(const litryn_publishing *p, const litryn_publishing_frame *frame,
                                  litryn_form_given given, unsigned fields,
                                  litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS])
{
    if (given == LITRYN_FORM_EXACT)
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length *const edge = frame->fit.grow == LITRYN_PUBLISHING_GROW_UP
                                                   ? &frame->fit.written_y
                                                   : &frame->lengths[LITRYN_PUBLISHING_Y];
    litryn_form_box how = {.given = given};
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        const unsigned unit =
            litryn_form_unit(p->source, p->revision, frame->origins[i], frame->own_origin);
        if (i <= LITRYN_PUBLISHING_HEIGHT)
        {
            how.units[i] = unit;
            how.before[i] = i == LITRYN_PUBLISHING_Y ? edge : &frame->lengths[i];
        }
        else if (fields & (1u << i))
        {
            TRY(litryn_form_settle(given, unit, &frame->lengths[i], false, &lengths[i]));
        }
    }
    litryn_quantity down; /* From its top to the edge written. */
    litryn_quantity y;
    TRY(litryn_publish_exact_step(as_length(*edge), as_length(frame->lengths[LITRYN_PUBLISHING_Y]),
                                  LITRYN_AUTHORED_OPERATOR_SUBTRACT, &down));
    TRY(litryn_publish_exact_step(as_length(lengths[LITRYN_PUBLISHING_Y]), down,
                                  LITRYN_AUTHORED_OPERATOR_ADD, &y));
    lengths[LITRYN_PUBLISHING_Y] = y.as.length;
    TRY(litryn_form_settle_box(&how, lengths));
    TRY(litryn_publish_exact_step(as_length(lengths[LITRYN_PUBLISHING_Y]), down,
                                  LITRYN_AUTHORED_OPERATOR_SUBTRACT, &y));
    lengths[LITRYN_PUBLISHING_Y] = y.as.length;
    return LITRYN_OK;
}

/* A frame's lengths that change, spelled: each its option's value, an inset's four edges alike one
 * length, and one of its edges alone that part of it (`edge`; EDGE_COUNT for none). */
typedef struct frame_change
{
    char spelled[LITRYN_PUBLISHING_FRAME_LENGTHS][64];
    litryn_option_change options[LITRYN_PUBLISHING_FRAME_LENGTHS];
    size_t count;
    unsigned edge;
} frame_change;

/* `changed`, of the `fields` given, each written in the typed `unit` where `exact`, else in its
 * option's own. */
static litryn_result frame_changes(const litryn_publishing *p, const litryn_publishing_frame *frame,
                                   const litryn_quantity_length *written, unsigned fields,
                                   unsigned changed, unsigned unit, bool exact, frame_change *out)
{
    static const char *const names[] = {[LITRYN_PUBLISHING_X] = "x",
                                        [LITRYN_PUBLISHING_Y] = "y",
                                        [LITRYN_PUBLISHING_WIDTH] = "width",
                                        [LITRYN_PUBLISHING_HEIGHT] = "height",
                                        [LITRYN_PUBLISHING_INSET_TOP] = "inset",
                                        [LITRYN_PUBLISHING_INSET_RIGHT] = "inset",
                                        [LITRYN_PUBLISHING_INSET_BOTTOM] = "inset",
                                        [LITRYN_PUBLISHING_INSET_LEFT] = "inset",
                                        [LITRYN_PUBLISHING_GUTTER] = "gutter"};
    const unsigned edges = 0xfu << LITRYN_PUBLISHING_INSET_TOP;
    const unsigned inset = fields & edges;
    const bool whole = inset == edges;
    out->count = 0;
    out->edge = LITRYN_PUBLISHING_EDGE_COUNT;
    for (unsigned i = LITRYN_PUBLISHING_INSET_TOP; i <= LITRYN_PUBLISHING_INSET_LEFT; ++i)
    {
        /* One edge, or all four alike. */
        if (whole ? !litryn_quantity_length_same(written[i], written[LITRYN_PUBLISHING_INSET_TOP])
                  : (inset & (1u << i)) && inset != 1u << i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (whole && (changed & edges))
    {
        changed = (changed & ~edges) | (1u << LITRYN_PUBLISHING_INSET_TOP);
    }
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        if (!(changed & (1u << i)))
        {
            continue;
        }
        const bool edge = (edges & (1u << i)) != 0;
        const litryn_authored_origin origin =
            edge && whole ? frame->inset_value : frame->origins[i];
        if ((!edge || whole) && litryn_publishing_reads_value(p, origin))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        const unsigned own =
            litryn_form_unit(p->source, p->revision, frame->origins[i], frame->own_origin);
        char *const spelled = out->spelled[i];
        TRY(litryn_form_length(spelled, sizeof(out->spelled[i]), written[i], exact ? unit : own,
                               own));
        out->edge = edge && !whole ? i - LITRYN_PUBLISHING_INSET_TOP : out->edge;
        out->options[out->count++] =
            (litryn_option_change){.name = names[i],
                                   .spelling = (const unsigned char *)spelled,
                                   .length = strlen(spelled),
                                   .first = i <= LITRYN_PUBLISHING_HEIGHT};
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_options_edit(const litryn_publishing *p, const litryn_source *source,
                                          litryn_u64 revision, litryn_authored_handle call,
                                          const litryn_option_change *changes, size_t count,
                                          bool compact, char *bytes, size_t capacity,
                                          litryn_source_edit *out)
{
    litryn_vector text = {0};
    litryn_source_edit edit = {0};
    litryn_result r = litryn_vector_init(&text, p->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_options_plan(p->allocator, source, p->id, revision, p->authored,
                                             call, NULL, changes, count, &text, &edit, compact)
                       : r;
    r = r == LITRYN_OK && edit.insert_length > capacity ? LITRYN_ERROR_LIMIT : r;
    r = r == LITRYN_OK ? litryn_publish_mutation_size(source, &edit, 1) : r;
    if (r == LITRYN_OK)
    {
        if (edit.insert_length)
        {
            memcpy(bytes, edit.insert, edit.insert_length);
        }
        edit.insert = bytes;
        *out = edit;
    }
    litryn_vector_destroy(&text);
    return r;
}

/* That change as one edit of the frame's options, spelled into `bytes`. */
static litryn_result frame_edit(const litryn_publishing *p, const litryn_source *source,
                                litryn_u64 revision, const litryn_publishing_frame *frame,
                                frame_change *change, char *bytes, size_t capacity,
                                litryn_publishing_geometry_plan *out)
{
    const bool compact = litryn_form_compact(source, revision, frame->own_origin, false);
    litryn_authored_handle call;
    litryn_vector record = {0}; /* An inset's, until it is written. */
    litryn_source_edit edit = {0};
    if (frame->node >= p->nodes.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    call = ((const litryn_publishing_node *)p->nodes.data)[frame->node].call;
    litryn_result r = litryn_vector_init(&record, p->allocator, 1, 1);
    for (size_t i = 0; r == LITRYN_OK && i < change->count; ++i)
    {
        litryn_option_change *const option = &change->options[i];
        if (change->edge != LITRYN_PUBLISHING_EDGE_COUNT && !strcmp(option->name, "inset"))
        {
            litryn_option_change part;
            r = litryn_options_edge_side(source, p->id, revision, p->authored, call, "inset",
                                         change->edge, option->spelling, option->length, compact,
                                         &record, &part);
            *option = r == LITRYN_OK && part.name ? part : change->options[--change->count];
        }
    }
    r = r == LITRYN_OK ? litryn_publish_options_edit(p, source, revision, call, change->options,
                                                     change->count, compact, bytes, capacity, &edit)
                       : r;
    if (r == LITRYN_OK)
    {
        *out = (litryn_publishing_geometry_plan){.edit = edit, .count = 1};
    }
    litryn_vector_destroy(&record);
    return r;
}

litryn_result litryn_publishing_frame_geometry(
    const litryn_publishing *p, const litryn_source *source, litryn_source_id id,
    litryn_u64 revision, const char *object, unsigned fields,
    const litryn_quantity_length asked[LITRYN_PUBLISHING_FRAME_LENGTHS], char *bytes,
    size_t capacity, litryn_publishing_geometry_plan *out, litryn_form_given given)
{
    const unsigned known = (1u << LITRYN_PUBLISHING_FRAME_LENGTHS) - 1;
    const unsigned unit = fields >> 16; /* The typed unit of the values it writes. */
    fields &= 0xffffu;
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !object || !fields || (fields & ~known) ||
        unit >= LITRYN_PUBLISHING_UNIT_COUNT || !asked || !bytes || !out ||
        given >= LITRYN_FORM_GIVEN_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->frames, object);
    const litryn_publishing_frame *frames = p->frames.data;
    litryn_publishing_frame frame = {
        .own_id = "", .own_page_id = "", .story_id = "", .next_id = "", .shape_id = ""};
    if (at == SIZE_MAX || at >= p->source_frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (frames[at].area)
    {
        return LITRYN_ERROR_RELATIONSHIP; /* Its geometry is its page's box (`area:`). */
    }
    if (frames[at].node < p->nodes.length &&
        litryn_publish_effect_of(p, (const litryn_publishing_node *)p->nodes.data + frames[at].node)
            ->arranged &&
        (fields & ((1u << LITRYN_PUBLISHING_X) | (1u << LITRYN_PUBLISHING_Y))))
    {
        return LITRYN_ERROR_RELATIONSHIP; /* Its place is its group's arrangement. */
    }
    frame = frames[at];
    if (frame.own_origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    litryn_quantity_length values[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        values[i] = fields & (1u << i) ? asked[i] : frame.lengths[i];
        if (!litryn_quantity_is_valid(as_length(values[i])) || values[i].em.numerator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(settle_frame(p, &frames[at], given, fields, values));
    unsigned changed = 0;
    for (unsigned i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        if (!(fields & (1u << i)))
        {
            continue;
        }
        const litryn_quantity q = as_length(values[i]);
        if (values[i].absolute.negative && i != LITRYN_PUBLISHING_X && i != LITRYN_PUBLISHING_Y)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bool equal = false;
        TRY(litryn_quantity_equal(
            q, (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = frame.lengths[i]},
            &equal));
        if (!equal)
        {
            if (frame.shaped && (i == LITRYN_PUBLISHING_WIDTH || i == LITRYN_PUBLISHING_HEIGHT))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A shaped frame's size is its shape's. */
            }
            if (frame.fit.grow && i == LITRYN_PUBLISHING_HEIGHT)
            {
                return LITRYN_ERROR_RELATIONSHIP; /* An auto-size frame's height is its text's. */
            }
            changed |= 1u << i;
        }
        frame.lengths[i] = values[i];
    }
    if (!litryn_publish_geometry(&frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* What each changed option is written as: with `grow: up`, y is the bottom edge, so a new top
     * moves it as far. */
    litryn_quantity_length written[LITRYN_PUBLISHING_FRAME_LENGTHS];
    memcpy(written, values, sizeof(written));
    if (frame.fit.grow == LITRYN_PUBLISHING_GROW_UP && (changed & (1u << LITRYN_PUBLISHING_Y)))
    {
        litryn_quantity moved;
        litryn_quantity edge;
        litryn_quantity_outcome outcome;
        TRY(litryn_quantity_binary(as_length(values[LITRYN_PUBLISHING_Y]),
                                   as_length(frames[at].lengths[LITRYN_PUBLISHING_Y]),
                                   LITRYN_AUTHORED_OPERATOR_SUBTRACT, &outcome, &moved));
        if (outcome == LITRYN_QUANTITY_EVALUATED)
        {
            TRY(litryn_quantity_binary(as_length(frame.fit.written_y), moved,
                                       LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &edge));
        }
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        written[LITRYN_PUBLISHING_Y] = edge.as.length;
    }
    frame_change change;
    TRY(frame_changes(p, &frames[at], written, fields, changed, unit, given == LITRYN_FORM_EXACT,
                      &change));
    if (!change.count)
    {
        *out = (litryn_publishing_geometry_plan){0};
        return LITRYN_OK;
    }
    return frame_edit(p, source, revision, &frames[at], &change, bytes, capacity, out);
}

bool litryn_publishing_reads_value(const litryn_publishing *p, litryn_authored_origin field)
{
    if (!p || !field.length)
    {
        return false;
    }
    const litryn_publishing_value_use *uses = p->value_uses.data;
    for (size_t i = 0; i < p->value_uses.length; ++i)
    {
        if (uses[i].origin.source_entry == field.source_entry &&
            uses[i].origin.start >= field.start &&
            uses[i].origin.start + uses[i].origin.length <= field.start + field.length)
        {
            return true;
        }
    }
    const litryn_authored_origin *inputs = p->input_reads.data;
    for (size_t i = 0; i < p->input_reads.length; ++i)
    {
        if (inputs[i].source_entry == field.source_entry && inputs[i].start >= field.start &&
            inputs[i].start + inputs[i].length <= field.start + field.length)
        {
            return true;
        }
    }
    /* A value function's call reads its declaration: its field is bound, though no name is. */
    const litryn_publishing_value_binding *bound = p->value_bindings.data;
    for (size_t i = 0; i < p->value_bindings.length; ++i)
    {
        if (bound[i].first_value == SIZE_MAX &&
            bound[i].origin.source_entry == field.source_entry &&
            bound[i].origin.start >= field.start &&
            bound[i].origin.start + bound[i].origin.length <= field.start + field.length)
        {
            return true;
        }
    }
    return false;
}

/* A face's `font-width:` as a percentage in tenths: 875 thousandths is `87.5%`. */
static int width_spelling(char *out, size_t size, unsigned width)
{
    return width % 10 ? snprintf(out, size, ", font-width: %u.%u%%", width / 10, width % 10)
                      : snprintf(out, size, ", font-width: %u%%", width / 10);
}

litryn_result litryn_publishing_font_add(const litryn_publishing *p, const litryn_source *source,
                                         litryn_source_id id, litryn_u64 revision,
                                         const litryn_publishing_new_face *faces, size_t count,
                                         char *bytes, size_t capacity, litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !faces || !count || !bytes ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const char *eol = litryn_form_line_ending(p->source, p->revision);
    litryn_vector declared;
    TRY(litryn_vector_init(&declared, p->allocator, 1, 1));
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        const litryn_publishing_new_face *f = faces + i;
        if (!f->family || !f->family[0] || !f->path ||
            !litryn_font_path_valid((const unsigned char *)f->path, strlen(f->path)) ||
            (f->weight && (f->weight < 100 || f->weight > 900)) || f->width > 10000)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        for (const char *c = f->family; *c && s == LITRYN_OK; ++c)
        {
            s = *c == '"' || *c == '\\' || (unsigned char)*c < 0x20 ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                    : LITRYN_OK;
        }
        /* The line, its family and path whole: `\font("family", file: "path", ...)`. */
        char index[32] = "";
        char weight[32] = "";
        char width[32] = "";
        const size_t path_length = strlen(f->path);
        if (path_length > 4 && (!strcmp(f->path + path_length - 4, ".ttc") ||
                                !strcmp(f->path + path_length - 4, ".otc")))
        {
            (void)snprintf(index, sizeof(index), ", index: %u", (unsigned)f->index);
        }
        else if (f->index)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (f->weight)
        {
            (void)snprintf(weight, sizeof(weight), ", font-weight: %u", f->weight);
        }
        if (f->width)
        {
            (void)width_spelling(width, sizeof(width), f->width);
        }
        const char *const parts[] = {
            i ? eol : "", "\\font(\"", f->family, "\", file: \"", f->path,
            "\"",         index,       weight,    width,          f->italic ? ", italic: true" : "",
            ")"};
        for (size_t k = 0; s == LITRYN_OK && k < sizeof(parts) / sizeof(*parts); ++k)
        {
            s = litryn_vector_append(&declared, parts[k], strlen(parts[k]));
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_publish_declaration_edit(p, source, revision, declared.data, declared.length,
                                            bytes, capacity, out);
    }
    litryn_vector_destroy(&declared);
    return s;
}

litryn_result litryn_publishing_value_set(const litryn_publishing *p, const litryn_source *source,
                                          litryn_source_id id, litryn_u64 revision,
                                          const char *value_id, const char *expression,
                                          size_t expression_length, char *bytes, size_t capacity,
                                          litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !value_id || !expression ||
        !expression_length || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->values, value_id);
    if (at == SIZE_MAX)
    {
        /* Any length of expression (DEVELOPMENT "No artificial limits"); the caller sizes `bytes`
         * to it. */
        static const char open[] = "\\let(";
        static const char middle[] = ": ";
        litryn_vector declared;
        TRY(litryn_vector_init(&declared, p->allocator, 1, 1));
        litryn_result s = litryn_vector_append(&declared, open, sizeof(open) - 1);
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&declared, value_id, strlen(value_id));
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&declared, middle, sizeof(middle) - 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&declared, expression, expression_length);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&declared, ")", 1);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_publish_declaration_edit(p, source, revision, declared.data, declared.length,
                                                bytes, capacity, out);
        }
        litryn_vector_destroy(&declared);
        return s;
    }
    const litryn_publishing_value *v = (const litryn_publishing_value *)p->values.data + at;
    if (!v->spelled.length || v->spelled.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Edit it in its library's or its file's source. */
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, v->spelled.start, v->spelled.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (expression_length > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_edit edit = {.start = v->spelled.start,
                               .delete_length = v->spelled.length,
                               .insert = bytes,
                               .insert_length = expression_length};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    memcpy(bytes, expression, expression_length);
    *out = edit;
    return LITRYN_OK;
}

/* The value written at `start` in the session's own file as an option's expression: the value
 * of a binding whose bytes start there and read a name, call a value function or compute, as
 * `font-size: base * 1.2` does. A literal is none: there is nothing to fix. */
static litryn_result expression_at(const litryn_publishing *p, size_t start,
                                   litryn_authored_handle *out, litryn_authored_origin *at)
{
    const litryn_authored_result *a = p->authored;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(a, &h);)
    {
        litryn_authored_node_info n;
        litryn_authored_entry e;
        TRY(litryn_authored_result_node(a, h, &n));
        if (n.kind != LITRYN_AUTHORED_BINDING || n.entry_count != 1)
        {
            continue;
        }
        TRY(litryn_authored_result_entry(a, h, 0, &e));
        litryn_authored_node_info value;
        TRY(litryn_authored_result_node(a, e.target, &value));
        bool found = false;
        for (size_t k = 0; k < value.origin_count && !found; ++k)
        {
            TRY(litryn_authored_result_origin(a, e.target, k, at));
            found =
                at->role == LITRYN_AUTHORED_ORIGIN_WHOLE && !at->source_entry && at->start == start;
        }
        if (!found || e.kind != LITRYN_AUTHORED_ENTRY_VALUE)
        {
            continue;
        }
        bool computed = value.kind == LITRYN_AUTHORED_SYMBOL ||
                        value.kind == LITRYN_AUTHORED_BINARY ||
                        value.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        if (value.kind == LITRYN_AUTHORED_UNARY && value.entry_count == 1)
        {
            /* `-x` computes; `-1in` is a literal's sign. */
            litryn_authored_entry operand;
            litryn_authored_node_info read;
            TRY(litryn_authored_result_entry(a, e.target, 0, &operand));
            TRY(litryn_authored_result_node(a, operand.target, &read));
            computed = read.kind != LITRYN_AUTHORED_NUMBER_LITERAL;
        }
        if (!computed || value.flags || value.issue_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = e.target;
        return LITRYN_OK;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The options the value at `start` stands among in the session's own file: the innermost argument
 * list around it. */
static litryn_result options_around(const litryn_authored_result *a, size_t start,
                                    litryn_authored_origin *out)
{
    *out = (litryn_authored_origin){0};
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(a, &h);)
    {
        litryn_authored_origin at;
        TRY(litryn_form_list(a, h, &at));
        if (at.length && !at.source_entry && at.start <= start && start - at.start < at.length &&
            (!out->length || at.length < out->length))
        {
            *out = at;
        }
    }
    return LITRYN_OK;
}

/* A quantity as a fixed value is written: a length in `unit`, its call's, where it is a short
 * decimal there (litryn_form_length), an em length alone, a ratio, an angle or a number. A length
 * holding both an absolute part and an em has no one literal. */
static int fixed_spelling(const litryn_quantity *q, bool em, unsigned unit, char *out, size_t size)
{
    if (q->kind == LITRYN_QUANTITY_LENGTH && q->as.length.em.numerator)
    {
        return em && !q->as.length.absolute.numerator
                   ? litryn_publish_exact_number(out, size, q->as.length.em, "em", 1)
                   : -1;
    }
    if (q->kind == LITRYN_QUANTITY_LENGTH)
    {
        return litryn_form_length(out, size, q->as.length, LITRYN_PUBLISHING_UNIT_DERIVED, unit) ==
                       LITRYN_OK
                   ? (int)strlen(out)
                   : -1;
    }
    return q->kind == LITRYN_QUANTITY_RATIO
               ? litryn_publish_exact_number(out, size, q->as.ratio, "%", 100)
           : q->kind == LITRYN_QUANTITY_ANGLE
               ? litryn_publish_exact_number(out, size, q->as.angle, "deg", 1)
           : q->kind == LITRYN_QUANTITY_SCALAR
               ? litryn_publish_exact_number(out, size, q->as.scalar, "", 1)
               : -1;
}

litryn_result litryn_publishing_value_given(const litryn_publishing *p, const litryn_source *source,
                                            litryn_source_id id, litryn_u64 revision, size_t start,
                                            char *out, size_t size, litryn_authored_origin *at)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !out || !size || !at)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_value_binding *rows = p->value_bindings.data;
    const litryn_publishing_value_binding *row = NULL;
    for (size_t i = 0; i < p->value_bindings.length && !row; ++i)
    {
        /* The session's own file's field: another file of the book's is fixed there. */
        row = rows[i].origin.start == start && !rows[i].origin.source_entry ? rows + i : NULL;
    }
    litryn_quantity value;
    if (row)
    {
        value = row->value;
        *at = row->origin;
    }
    else
    {
        /* A field the graph does not read, a text property among them: evaluated here, with
         * the graph's shared values and value functions, exactly as typography reads it. */
        litryn_authored_handle expression;
        TRY(expression_at(p, start, &expression, at));
        litryn_publishing_names scope;
        const litryn_quantity_names *names =
            litryn_publishing_names_init(&scope, p, source, id, p->authored);
        litryn_quantity_evaluation q;
        TRY(litryn_quantity_evaluate_named(p->allocator, source, id, p->authored, expression, names,
                                           NULL, &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        value = q.value;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, at->start, at->length, litryn_publish_scan_comment,
                            &scan));
    litryn_authored_origin list;
    TRY(options_around(p->authored, start, &list));
    const unsigned unit = litryn_form_unit(source, revision, *at, list);
    /* Graph fields hold neither em nor a contextual ratio, except the Ratios named by their field
     * and a split paragraph's gutter, an em of which is not fixed here; a text property's em is
     * its own literal. */
    const int n = scan.found ? -1 : fixed_spelling(&value, !row, unit, out, size);
    return n < 0 || (size_t)n >= size ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

litryn_result litryn_publishing_value_fix(const litryn_publishing *p, const litryn_source *source,
                                          litryn_source_id id, litryn_u64 revision, size_t start,
                                          char *bytes, size_t capacity, litryn_source_edit *out)
{
    if (!bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char spelling[128];
    litryn_authored_origin at;
    TRY(litryn_publishing_value_given(p, source, id, revision, start, spelling, sizeof(spelling),
                                      &at));
    const size_t n = strlen(spelling);
    if (n > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_edit edit = {
        .start = at.start, .delete_length = at.length, .insert = bytes, .insert_length = n};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    memcpy(bytes, spelling, n);
    *out = edit;
    return LITRYN_OK;
}

void litryn_publishing_resource_path(const unsigned char digest[32],
                                     litryn_publishing_file_format format, char *out, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    char hex[65];
    for (size_t i = 0; i < 32; ++i)
    {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 15];
    }
    hex[64] = 0;
    (void)snprintf(out, size, "images/%s.%s", hex,
                   format == LITRYN_PUBLISHING_JPEG   ? "jpg"
                   : format == LITRYN_PUBLISHING_PDF  ? "pdf"
                   : format == LITRYN_PUBLISHING_SVG  ? "svg"
                   : format == LITRYN_PUBLISHING_TIFF ? "tif"
                                                      : "png");
}

/* A text line as a style property's edit may spell it: names, `none` among them, `true`, numbers
 * with their units and the punctuation of a record and a list, its parentheses and brackets
 * balanced, so the edit can only ever write one value. */
static bool text_line_spelling(const unsigned char *text, size_t length)
{
    if (!text || !length || (length == 5 && !memcmp(text, "false", 5)))
    {
        return false;
    }
    int round = 0;
    int square = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char ch = text[i];
        round += ch == '(' ? 1 : ch == ')' ? -1 : 0;
        square += ch == '[' ? 1 : ch == ']' ? -1 : 0;
        if (round < 0 || square < 0 ||
            !((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              (ch && strchr("-.:,%() []", (int)ch))))
        {
            return false;
        }
    }
    return !round && !square && text[0] != ' ' && text[length - 1] != ' ';
}

/* Whether `text` is a character transform the planner writes (litryn_content_transform_valid): a
 * decimal with at most six decimals and its unit, `baseline-shift` in pt (-1000 to 1000) or em
 * (-100 to 100), a scale in % (1 to 1000), `slant` in deg (-85 to 85); `font-width` in % (1 to
 * 1000) with at most one decimal. */
static bool transform_spelling(litryn_presentation_property field, const unsigned char *text,
                               size_t length)
{
    static const struct
    {
        const char *unit;
        litryn_u64 low, high; /* Whole units; low is a magnitude below zero. */
        litryn_presentation_property field;
        bool negative;
    } units[] = {{"pt", 1000, 1000, LITRYN_PRESENTATION_BASELINE_SHIFT, true},
                 {"em", 100, 100, LITRYN_PRESENTATION_BASELINE_SHIFT, true},
                 {"%", 1, 1000, LITRYN_PRESENTATION_HORIZONTAL_SCALE, false},
                 {"%", 1, 1000, LITRYN_PRESENTATION_VERTICAL_SCALE, false},
                 {"deg", 85, 85, LITRYN_PRESENTATION_SLANT, true},
                 {"%", 1, 1000, LITRYN_PRESENTATION_FONT_WIDTH, false}};

    if (!text || !length || length > 24)
    {
        return false;
    }
    for (size_t u = 0; u < sizeof(units) / sizeof(*units); ++u)
    {
        const size_t suffix = strlen(units[u].unit);
        if (units[u].field != field || length <= suffix ||
            memcmp(text + length - suffix, units[u].unit, suffix))
        {
            continue;
        }
        const bool negative = text[0] == '-';
        if (negative && !units[u].negative)
        {
            return false;
        }
        litryn_u64 value = 0;
        litryn_u64 scale = 1;
        size_t digits = 0;
        size_t decimals = 0;
        bool point = false;
        for (size_t at = negative; at < length - suffix; ++at)
        {
            if (text[at] == '.' && !point && digits)
            {
                point = true;
                continue;
            }
            /* A font width is in whole thousandths: one decimal of a percent. */
            const size_t most = field == LITRYN_PRESENTATION_FONT_WIDTH ? 1 : 6;
            if (text[at] < '0' || text[at] > '9' || (point && ++decimals > most) || ++digits > 12)
            {
                return false;
            }
            value = value * 10 + (litryn_u64)(text[at] - '0');
            scale *= point ? 10 : 1;
        }
        if (!digits || (point && !decimals))
        {
            return false;
        }
        /* value / scale within [-low, high], a scale's from its least (low) up. */
        return units[u].negative ? value <= (negative ? units[u].low : units[u].high) * scale
                                 : value >= units[u].low * scale && value <= units[u].high * scale;
    }
    return false;
}

/* Whether `text` is a `tracking` the planner writes: a decimal em length from -0.1em to 1em,
 * `-0.02em` or `0.1em`, with at most six decimals. */
static bool tracking_spelling(const unsigned char *text, size_t length)
{
    if (!text || length < 3 || length > 16 || memcmp(text + length - 2, "em", 2))
    {
        return false;
    }
    size_t at = 0;
    const bool negative = text[0] == '-';
    at += negative;
    litryn_u64 value = 0;
    litryn_u64 scale = 1;
    size_t digits = 0;
    size_t decimals = 0;
    bool point = false;
    for (; at < length - 2; ++at)
    {
        if (text[at] == '.' && !point && digits)
        {
            point = true;
            continue;
        }
        if (text[at] < '0' || text[at] > '9' || (point && ++decimals > 6))
        {
            return false;
        }
        value = value * 10 + (litryn_u64)(text[at] - '0');
        scale *= point ? 10 : 1;
        ++digits;
    }
    if (!digits || (point && !decimals))
    {
        return false;
    }
    /* -1/10 <= value/scale <= 1. */
    return negative ? value * 10 <= scale : value <= scale;
}

/* Whether `text` is a value an OpenType property takes: one of its words, a Boolean, or for
 * stylistic sets a list of numbers from 1 to 20, `[1, 3]`. */
static bool opentype_spelling(litryn_presentation_property field, const unsigned char *text,
                              size_t length)
{
    if (!text || !length || length > 120)
    {
        return false;
    }
    if (field <= LITRYN_PRESENTATION_DIGIT_SPACING || field == LITRYN_PRESENTATION_KERNING)
    {
        unsigned word;
        return litryn_presentation_choice(field, text, length, &word);
    }
    char value[128];
    memcpy(value, text, length);
    value[length] = 0;
    if (field != LITRYN_PRESENTATION_STYLISTIC_SETS)
    {
        return !strcmp(value, "true") || !strcmp(value, "false");
    }
    /* `[` numbers 1-20 separated by `, ` `]`. */
    if (value[0] != '[' || value[length - 1] != ']')
    {
        return false;
    }
    for (size_t at = 1; at < length - 1;)
    {
        unsigned n = 0;
        size_t digits = 0;
        while (at < length - 1 && value[at] >= '0' && value[at] <= '9' && digits < 3)
        {
            n = n * 10 + (unsigned)(value[at++] - '0');
            ++digits;
        }
        if (!digits || n < 1 || n > 20)
        {
            return false;
        }
        if (at < length - 1)
        {
            if (value[at] != ',' || value[at + 1] != ' ')
            {
                return false;
            }
            at += 2;
        }
    }
    return true;
}

/* A share or a Lab coordinate in hundredths, as source writes it: `12.5`, `-40`. */
static int hundredths_text(char *out, size_t size, litryn_i64 v)
{
    const char *sign = v < 0 ? "-" : "";
    const unsigned long long m = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    const unsigned fraction = (unsigned)(m % 100);
    return !fraction       ? snprintf(out, size, "%s%llu", sign, m / 100)
           : fraction % 10 ? snprintf(out, size, "%s%llu.%02u", sign, m / 100, fraction)
                           : snprintf(out, size, "%s%llu.%u", sign, m / 100, fraction / 10);
}

int litryn_publishing_number_text(char *out, size_t size, double value)
{
    char local[32]; /* `%g` takes at most 13 bytes around its point. */
    const int n = snprintf(local, sizeof(local), "%g", value);
    if (n < 0 || (size_t)n >= sizeof(local))
    {
        return -1;
    }
    /* Every byte but a digit, a sign and the exponent's mark is the locale's point. */
    size_t length = 0;
    for (size_t i = 0; i < (size_t)n; ++i)
    {
        const bool own = strchr("0123456789+-e", local[i]) != NULL;
        if (own || !length || local[length - 1] != '.')
        {
            local[length++] = own ? local[i] : '.';
        }
    }
    local[length] = 0;
    return snprintf(out, size, "%s", local);
}

static bool write_text(litryn_publishing_text_fn write, void *user, const char *text)
{
    const size_t length = strlen(text);
    return !length || write(user, text, length);
}

/* A colour in print, spelled as its record and then its preview: `(c: 80%, m: 10%, y: 0%, k: 20%)
 * #29b8cc`, `(gray: 40%)`, `(l: 60, a: 30, b: -40)`, `(spot: "Name") 40%` or `registration
 * 100%`. */
static bool write_color(const litryn_publishing_value *v, litryn_publishing_text_fn write,
                        void *user)
{
    const litryn_ink *ink = &v->ink;
    char part[4][24];
    for (size_t i = 0; i < 4; ++i)
    {
        const litryn_i64 value =
            ink->space == LITRYN_INK_LAB
                ? (i ? (litryn_i64)ink->value[i] - LITRYN_INK_LAB_OFFSET : ink->value[i])
                : ink->value[i];
        (void)hundredths_text(part[i], sizeof(part[i]), value);
    }
    char preview[16];
    (void)snprintf(preview, sizeof(preview), " #%06x", (unsigned)(v->rgb & 0xffffffu));
    char record[160];
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            (void)snprintf(record, sizeof(record), "(gray: %s%%)", part[0]);
            break;
        case LITRYN_INK_CMYK:
            (void)snprintf(record, sizeof(record), "(c: %s%%, m: %s%%, y: %s%%, k: %s%%)", part[0],
                           part[1], part[2], part[3]);
            break;
        case LITRYN_INK_LAB:
            (void)snprintf(record, sizeof(record), "(l: %s, a: %s, b: %s)", part[0], part[1],
                           part[2]);
            break;
        case LITRYN_INK_REGISTRATION:
            (void)snprintf(record, sizeof(record), "registration %s%%", part[0]);
            break;
        default:
            if (!write_text(write, user, "(spot: \"") || !write_text(write, user, v->spot_name))
            {
                return false;
            }
            (void)snprintf(record, sizeof(record), "\") %s%%", part[0]);
            break;
    }
    return write_text(write, user, record) && write_text(write, user, preview);
}

/* A gradient as CSS draws it, a stop at a time; one whose stops are not held, by its kind. */
static bool write_gradient(const litryn_stop_table *stops, const litryn_gradient *g,
                           litryn_publishing_text_fn write, void *user)
{
    const litryn_gradient_stop *stop = NULL;
    size_t count = 0;
    if (!litryn_stop_table_gradient(stops, g->stops, &stop, &count))
    {
        return write_text(write, user, "gradient");
    }
    char number[32];
    char part[64];
    const double degrees = (g->angle.negative ? -1.0 : 1.0) * (double)g->angle.numerator /
                           (double)g->angle.denominator;
    (void)litryn_publishing_number_text(number, sizeof(number), 90.0 - degrees);
    (void)snprintf(part, sizeof(part), "linear-gradient(%sdeg", number);
    if (!write_text(write, user, g->radial ? "radial-gradient(" : part))
    {
        return false;
    }
    for (size_t k = 0; k < count; ++k)
    {
        const double at = 100.0 * (double)stop[k].at.numerator / (double)stop[k].at.denominator;
        (void)litryn_publishing_number_text(number, sizeof(number), at);
        (void)snprintf(part, sizeof(part), "%s#%06x %s%%", k || !g->radial ? ", " : "",
                       (unsigned)stop[k].rgb, number);
        if (!write_text(write, user, part))
        {
            return false;
        }
    }
    return write_text(write, user, ")");
}

bool litryn_publishing_value_write(const litryn_stop_table *stops, const litryn_publishing_value *v,
                                   litryn_publishing_text_fn write, void *user)
{
    char part[160];
    switch (v->kind)
    {
        case LITRYN_PUBLISHING_VALUE_OUTLINE:
            return write_text(write, user, "outline");
        case LITRYN_PUBLISHING_VALUE_LINE:
            return write_text(write, user, "line");
        /* A string, record or list as written; a library's, which carries no bytes, by its
         * kind. */
        case LITRYN_PUBLISHING_VALUE_STRING:
            return write_text(write, user, v->text[0] ? v->text : "string");
        case LITRYN_PUBLISHING_VALUE_RECORD:
            return write_text(write, user, v->text[0] ? v->text : "record");
        case LITRYN_PUBLISHING_VALUE_LIST:
            return write_text(write, user, v->text[0] ? v->text : "list");
        case LITRYN_PUBLISHING_VALUE_GRADIENT:
            return write_gradient(stops, &v->gradient, write, user);
        case LITRYN_PUBLISHING_VALUE_COLOR:
            if (v->ink.space)
            {
                return write_color(v, write, user);
            }
            (void)snprintf(part, sizeof(part), "(r: %u, g: %u, b: %u)", (unsigned)(v->rgb >> 16),
                           (unsigned)(v->rgb >> 8 & 0xffu), (unsigned)(v->rgb & 0xffu));
            return write_text(write, user, part);
        default:
            return litryn_publishing_value_spell(&v->value, part, sizeof(part)) < 0 ||
                   write_text(write, user, part);
    }
}

int litryn_publishing_value_spell(const litryn_quantity *value, char *out, size_t size)
{
    char a[64];
    char b[64];
    switch (value->kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            return litryn_publish_exact_number(out, size, value->as.scalar, "", 1);
        case LITRYN_QUANTITY_RATIO:
            return litryn_publish_exact_number(out, size, value->as.ratio, "%", 100);
        case LITRYN_QUANTITY_ANGLE:
            return litryn_publish_exact_number(out, size, value->as.angle, "deg", 1);
        case LITRYN_QUANTITY_LENGTH:
            if (!value->as.length.em.numerator)
            {
                return litryn_publish_inch_spelling(
                    out, size, "", value->as.length.absolute.negative,
                    value->as.length.absolute.numerator, value->as.length.absolute.denominator);
            }
            if (!value->as.length.absolute.numerator)
            {
                return litryn_publish_exact_number(out, size, value->as.length.em, "em", 1);
            }
            if (litryn_publish_inch_spelling(a, sizeof(a), "", value->as.length.absolute.negative,
                                             value->as.length.absolute.numerator,
                                             value->as.length.absolute.denominator) < 0 ||
                litryn_publish_exact_number(b, sizeof(b), value->as.length.em, "em", 1) < 0)
            {
                return -1;
            }
            return snprintf(out, size, "%s + %s", a, b);
    }
    return -1;
}
