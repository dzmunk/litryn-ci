/* Source plans for pages and frames: reordered pages, threads, frame properties, created frames,
 * styles and pages, extended threads, page numbering, counter styles and graphic options. */
#include "color_value.h"
#include "command_names.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

void litryn_publishing_page_plan_destroy(litryn_publishing_page_plan *plan)
{
    if (plan)
    {
        litryn_deallocate(plan->allocator, plan->bytes, plan->length, 1);
        if (plan->edits)
        {
            litryn_deallocate(plan->allocator, plan->edits, plan->capacity * sizeof(*plan->edits),
                              _Alignof(litryn_source_edit));
        }
        *plan = (litryn_publishing_page_plan){0};
    }
}

/* Page-order units in declaration order: declared pages and declared flows. */
static size_t page_units(const litryn_publishing *p, const char **ids,
                         litryn_authored_origin *origins)
{
    const litryn_publishing_page *pages = p->pages.data;
    const litryn_publishing_sequence *sequences = p->sequences.data;
    size_t count = 0;
    size_t declared = 0;
    for (size_t at = 0;; ++at)
    {
        for (size_t t = 0; t < p->sequences.length; ++t)
        {
            if (sequences[t].position == at)
            {
                ids[count] = sequences[t].id;
                origins[count++] = sequences[t].declaration;
            }
        }
        /* Generated pages, and pages written inside a paginate's text, move with their flow; a
         * blank page before a spread is no unit of its own. */
        while (declared < p->pages.length &&
               (pages[declared].sequence != SIZE_MAX || pages[declared].inserted ||
                pages[declared].opening == LITRYN_PUBLISHING_PAGE_BLANK))
        {
            ++declared;
        }
        if (declared == p->pages.length)
        {
            return count;
        }
        ids[count] = pages[declared].own_id;
        origins[count++] = pages[declared++].declaration;
    }
}

static litryn_result reorder_units(litryn_allocator allocator, const litryn_publishing *p,
                                   const litryn_source *source, litryn_u64 revision,
                                   const char *const *order, size_t count, const char **ids,
                                   litryn_authored_origin *units, bool *seen, size_t *indices,
                                   litryn_publishing_page_plan *out);

litryn_result litryn_publishing_reorder_pages(litryn_allocator allocator,
                                              const litryn_publishing *p,
                                              const litryn_source *source, litryn_source_id id,
                                              litryn_u64 revision, const char *const *order,
                                              size_t count, litryn_publishing_page_plan *out)
{
    if (!litryn_allocator_is_valid(allocator) || !p || source != p->source ||
        id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !order || !out || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The units' scratch, sized to the declared pages and flows (DEVELOPMENT "No artificial
     * limits"). */
    const size_t most = p->pages.length + p->sequences.length;
    const size_t width =
        sizeof(const char *) + sizeof(litryn_authored_origin) + sizeof(size_t) + sizeof(bool);
    if (most > SIZE_MAX / width)
    {
        return LITRYN_ERROR_OVERFLOW;
    }

    /* Small orders use the stack, so a refused request allocates nothing; larger ones allocate. */
    enum
    {
        STACK_UNITS = 64
    };

    union
    {
        litryn_authored_origin align;
        unsigned char bytes[STACK_UNITS * (sizeof(const char *) + sizeof(litryn_authored_origin) +
                                           sizeof(size_t) + sizeof(bool)) +
                            1];
    } local;

    void *scratch = local.bytes;
    if (most > STACK_UNITS)
    {
        TRY(litryn_allocate(allocator, most * width + 1, _Alignof(litryn_authored_origin),
                            &scratch));
    }
    memset(scratch, 0, most * width + 1);
    litryn_authored_origin *units = scratch;
    const char **ids = (const char **)(void *)(units + most);
    size_t *indices = (size_t *)(void *)(ids + most);
    bool *seen = (bool *)(void *)(indices + most);
    const litryn_result r = count != page_units(p, ids, units)
                                ? LITRYN_ERROR_INVALID_ARGUMENT
                                : reorder_units(allocator, p, source, revision, order, count, ids,
                                                units, seen, indices, out);
    if (scratch != local.bytes)
    {
        litryn_deallocate(allocator, scratch, most * width + 1, _Alignof(litryn_authored_origin));
    }
    return r;
}

static litryn_result reorder_units(litryn_allocator allocator, const litryn_publishing *p,
                                   const litryn_source *source, litryn_u64 revision,
                                   const char *const *order, size_t count, const char **ids,
                                   litryn_authored_origin *units, bool *seen, size_t *indices,
                                   litryn_publishing_page_plan *out)
{
    (void)p;
    litryn_publishing_page_plan plan = {.allocator = allocator};
    const size_t source_length = litryn_source_length(source);
    size_t own_end = 0; /* The end of the last unit of the session's own file. */
    for (size_t i = 0; i < count; ++i)
    {
        if (!order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        indices[i] = SIZE_MAX;
        for (size_t k = 0; k < count; ++k)
        {
            if (!strcmp(ids[k], order[i]))
            {
                indices[i] = k;
            }
        }
        if (indices[i] == SIZE_MAX || seen[indices[i]])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        seen[indices[i]] = true;
        const litryn_authored_origin origin = units[i];
        /* In a book (LANGUAGE §7) another file's unit stands where it is: its bytes are that
         * file's, so it neither moves nor takes another's place. */
        if (origin.source_entry || units[indices[i]].source_entry)
        {
            if (indices[i] != i)
            {
                out->included = true;
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        if (!origin.length || origin.start > source_length ||
            origin.length > source_length - origin.start || origin.start < own_end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        own_end = origin.start + origin.length;
        if (indices[i] != i)
        {
            const size_t length = units[indices[i]].length;
            if (length > source_length - plan.length)
            {
                return LITRYN_ERROR_LIMIT;
            }
            plan.length += length;
        }
    }
    if (plan.length)
    {
        TRY(litryn_allocate(allocator, plan.length, 1, (void **)&plan.bytes));
    }
    if (plan.length)
    {
        const litryn_result listed =
            litryn_allocate(allocator, count * sizeof(*plan.edits), _Alignof(litryn_source_edit),
                            (void **)&plan.edits);
        if (listed != LITRYN_OK)
        {
            litryn_publishing_page_plan_destroy(&plan);
            return listed;
        }
        plan.capacity = count;
    }
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (indices[i] == i)
        {
            continue;
        }
        const litryn_authored_origin from = units[indices[i]];
        const litryn_authored_origin to = units[i];
        const litryn_result result =
            litryn_source_copy(source, revision, from.start, from.length, plan.bytes + offset);
        if (result != LITRYN_OK)
        {
            litryn_publishing_page_plan_destroy(&plan);
            return result;
        }
        plan.edits[plan.count++] = (litryn_source_edit){.start = to.start,
                                                        .delete_length = to.length,
                                                        .insert = plan.bytes + offset,
                                                        .insert_length = from.length};
        offset += from.length;
    }
    *out = plan;
    return LITRYN_OK;
}

/* The authored successor of a source frame; generated continuation frames have
 * no source link and read as the end of the explicit chain. */
static size_t source_next(const litryn_publishing *p, const litryn_publishing_frame *f)
{
    return f->own_next < p->source_frame_count ? f->own_next : SIZE_MAX;
}

/* Encode a page placement. A generated page is written as its flow plus the
 * retained occurrence. Changing an existing placement replaces the page value and,
 * when present, the occurrence binding that directly follows it (moving away from
 * a generated page releases its retention in the same edit). */
/* The spaces and tabs before `at` on its line, however many: *blank when nothing else precedes it
 * there. */
litryn_result litryn_publish_indent_width(const litryn_publishing *p, size_t at, size_t *width,
                                          bool *blank)
{
    size_t used = 0;
    char byte = 0;
    while (used < at)
    {
        TRY(litryn_source_copy(p->source, p->revision, at - used - 1, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++used;
    }
    *blank = used == at || byte == '\n' || byte == '\r';
    *width = used;
    return LITRYN_OK;
}

/* Those bytes, measured first and held whole in `a`: the indent, then two spaces more for a child
 * line, then NUL (width + 3 bytes, released by litryn_publish_indent_release). The indent alone is
 * its first `width` bytes. */
litryn_result litryn_publish_line_indent(const litryn_publishing *p, litryn_allocator a, size_t at,
                                         char **indent, size_t *width, bool *blank)
{
    *indent = NULL;
    TRY(litryn_publish_indent_width(p, at, width, blank));
    if (*width > SIZE_MAX - 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *text = NULL;
    TRY(litryn_allocate(a, *width + 3, 1, (void **)&text));
    const litryn_result r =
        *width ? litryn_source_copy(p->source, p->revision, at - *width, *width, text) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, text, *width + 3, 1);
        return r;
    }
    memcpy(text + *width, "  ", 3);
    *indent = text;
    return LITRYN_OK;
}

void litryn_publish_indent_release(litryn_allocator a, char *indent, size_t width)
{
    if (indent)
    {
        litryn_deallocate(a, indent, width + 3, 1);
    }
}

litryn_result litryn_publish_put(litryn_vector *out, const char *bytes, size_t length)
{
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* Append a fresh declaration, its continuation lines indented by `width` bytes of `indent`. */
static litryn_result indented_record(litryn_vector *out, const char *record, size_t length,
                                     const char *eol, const char *indent, size_t width)
{
    const size_t newline = strlen(eol);
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (i + newline <= length && !memcmp(record + i, eol, newline))
        {
            TRY(litryn_publish_put(out, record + from, i + newline - from));
            TRY(litryn_publish_put(out, indent, width));
            i += newline - 1;
            from = i + 1;
        }
    }
    return litryn_publish_put(out, record + from, length - from);
}

litryn_result litryn_publish_text_add(char *out, size_t capacity, size_t *used, const char *text)
{
    const size_t length = strlen(text);
    if (length > capacity - *used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(out + *used, text, length);
    *used += length;
    return LITRYN_OK;
}

/* One insertion making `record` the last child of an ordered body, appended to `out`: on its own
 * line above a closing brace on its own line, between empty braces, directly before the brace of a
 * body written on one line, or in new braces after a declaration that has none. A `fresh` record
 * is generated here and takes the body's indentation on its continuation lines; a moved one keeps
 * its own bytes, so only the insertion point is shaped. Indentation of any width is copied whole.
 */
litryn_result litryn_publish_body_insertion(const litryn_publishing *p,
                                            litryn_authored_origin declaration,
                                            litryn_authored_origin body, const char *record,
                                            size_t length, bool fresh, litryn_vector *out,
                                            size_t *start)
{
    const char *eol = litryn_publish_declaration_newline(p);
    const size_t newline = strlen(eol);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    /* The child's indentation is the indent and two spaces; the parent's, its first `width`. */
    if (!body.length)
    {
        TRY(litryn_publish_line_indent(p, p->allocator, declaration.start, &indent, &width,
                                       &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = declaration.start + declaration.length;
        litryn_result r = litryn_publish_put(out, "{", 1);
        r = r == LITRYN_OK ? litryn_publish_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, indent, blank ? width : 0) : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, "}", 1) : r;
        litryn_publish_indent_release(p->allocator, indent, width);
        return r;
    }
    const size_t close = body.start + body.length - 1;
    TRY(litryn_publish_line_indent(p, p->allocator, close, &indent, &width, &blank));
    litryn_result r = LITRYN_OK;
    if (blank)
    {
        const size_t child_width = width + 2;
        *start = close - width;
        r = litryn_publish_put(out, indent, child_width);
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, indent, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, eol, newline) : r;
    }
    else if (body.length == 2)
    {
        litryn_publish_indent_release(p->allocator, indent, width);
        TRY(litryn_publish_line_indent(p, p->allocator, declaration.start, &indent, &width,
                                       &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = close;
        r = litryn_publish_put(out, eol, newline);
        r = r == LITRYN_OK ? litryn_publish_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_publish_put(out, indent, blank ? width : 0) : r;
    }
    else
    {
        *start = close;
        r = indented_record(out, record, length, eol, "", 0);
    }
    litryn_publish_indent_release(p->allocator, indent, width);
    return r;
}

/* Where a new object on `page` goes: the end of the page's body. A generated page takes none. */
litryn_result litryn_publish_object_insertion(const litryn_publishing *p, size_t page,
                                              const char *record, size_t length, litryn_vector *out,
                                              size_t *start)
{
    const litryn_publishing_page *row = litryn_publishing_page_definition_at(p, page);
    const litryn_publishing_owner *owners = p->owners.data;
    if (row->sequence == SIZE_MAX && row->opening != LITRYN_PUBLISHING_PAGE_BLANK)
    {
        const litryn_publishing_owner *owner = owners + row->owner;
        return litryn_publish_body_insertion(p, owner->declaration, owner->body, record, length,
                                             true, out, start);
    }
    /* A generated page holds nothing authored but its decorations (LANGUAGE §4): write a
     * page inside the paginate's text instead. */
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result thread_plan(const litryn_publishing *p, const litryn_source *source,
                                 litryn_u64 revision, size_t story, const char *const *order,
                                 size_t count, char *bytes, size_t capacity, void *scratch,
                                 litryn_publishing_thread_plan *out);

void litryn_publishing_thread_plan_destroy(litryn_publishing_thread_plan *plan)
{
    if (plan && plan->edits)
    {
        litryn_deallocate(plan->allocator, plan->edits, plan->capacity * sizeof(*plan->edits),
                          _Alignof(litryn_source_edit));
        plan->edits = NULL;
    }
}

litryn_result litryn_publishing_thread(const litryn_publishing *p, const litryn_source *source,
                                       litryn_source_id id, litryn_u64 revision,
                                       const char *story_id, const char *const *order, size_t count,
                                       char *bytes, size_t capacity,
                                       litryn_publishing_thread_plan *out)
{
    if (!p || source != p->source || id.value != p->id.value || revision != p->revision ||
        revision != litryn_source_revision(source) || !story_id || (count && !order) || !bytes ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t story = find(&p->stories, story_id);
    if (!litryn_publish_declared_story(p, story))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *frames = p->frames.data;
    size_t expected = 0;
    for (size_t i = 0; i < p->source_frame_count; ++i)
    {
        expected += frames[i].story == story;
    }
    if (count != expected)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Seen flags, one a frame (DEVELOPMENT "No artificial limits"). */
    const size_t scratch_bytes = p->source_frame_count;
    void *scratch = NULL;
    if (scratch_bytes)
    {
        TRY(litryn_allocate(p->allocator, scratch_bytes, _Alignof(size_t), &scratch));
        memset(scratch, 0, scratch_bytes);
    }
    const litryn_result r =
        thread_plan(p, source, revision, story, order, count, bytes, capacity, scratch, out);
    if (scratch)
    {
        litryn_deallocate(p->allocator, scratch, scratch_bytes, _Alignof(size_t));
    }
    return r;
}

static litryn_result thread_plan(const litryn_publishing *p, const litryn_source *source,
                                 litryn_u64 revision, size_t story, const char *const *order,
                                 size_t count, char *bytes, size_t capacity, void *scratch,
                                 litryn_publishing_thread_plan *out)
{
    /* The story's `through:` list, rewritten whole in the new order (LANGUAGE §4). */
    const litryn_publishing_frame *frames = p->frames.data;
    const litryn_publishing_story *t = (const litryn_publishing_story *)p->stories.data + story;
    if (t->through.source_entry || t->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book's (LANGUAGE §7). */
    }
    bool *seen = scratch;
    size_t total = 0;
    bool same = true;
    for (size_t i = 0, at = t->first_frame; i < count; ++i)
    {
        if (!order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t index = find(&p->frames, order[i]);
        if (index >= p->source_frame_count || frames[index].story != story || seen[index])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        seen[index] = true;
        same &= index == at;
        at = at == SIZE_MAX ? SIZE_MAX : source_next(p, frames + at);
        total += strlen(frames[index].own_id) + 2;
    }
    if (same)
    {
        *out = (litryn_publishing_thread_plan){.allocator = p->allocator};
        return LITRYN_OK;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, t->through.start, t->through.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found || !t->through.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (total + 2 > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool spaced = litryn_publish_list_spaced(source, revision, t);
    size_t n = 0;
    bytes[n++] = '[';
    for (size_t i = 0; i < count; ++i)
    {
        const size_t index = find(&p->frames, order[i]);
        if (i)
        {
            bytes[n++] = ',';
            if (spaced)
            {
                bytes[n++] = ' ';
            }
        }
        memcpy(bytes + n, frames[index].own_id, strlen(frames[index].own_id));
        n += strlen(frames[index].own_id);
    }
    bytes[n++] = ']';
    litryn_publishing_thread_plan plan = {.allocator = p->allocator, .capacity = 1};
    TRY(litryn_allocate(p->allocator, sizeof(*plan.edits), _Alignof(litryn_source_edit),
                        (void **)&plan.edits));
    plan.edits[0] = (litryn_source_edit){.start = t->through.start,
                                         .delete_length = t->through.length,
                                         .insert = bytes,
                                         .insert_length = n};
    plan.count = 1;
    const litryn_result r = litryn_publish_mutation_size(source, plan.edits, 1);
    if (r != LITRYN_OK)
    {
        litryn_publishing_thread_plan_destroy(&plan);
        return r;
    }
    *out = plan;
    return LITRYN_OK;
}

const char *litryn_publish_declaration_newline(const litryn_publishing *p)
{
    litryn_parser_cursor cursor;
    if (litryn_parser_cursor_init(p->source, p->revision, &cursor) != LITRYN_OK)
    {
        return "\n";
    }
    while (cursor.position < cursor.length)
    {
        const int byte = litryn_parser_peek(&cursor, 0);
        if (byte == '\r')
        {
            return litryn_parser_peek(&cursor, 1) == '\n' ? "\r\n" : "\r";
        }
        if (byte == '\n')
        {
            return "\n";
        }
        litryn_parser_advance(&cursor, 1);
    }
    return "\n";
}

bool litryn_publish_mutation_source(const litryn_publishing *p, const litryn_source *source,
                                    litryn_source_id id, litryn_u64 revision)
{
    return p && source == p->source && id.value == p->id.value && revision == p->revision &&
           revision == litryn_source_revision(source);
}

litryn_result litryn_publish_frame_plan_add(litryn_publishing_frame_plan *plan, size_t start,
                                            size_t length, const char *insert, size_t count)
{
    if (plan->count >= sizeof(plan->edits) / sizeof(plan->edits[0]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t place = plan->count;
    while (place && plan->edits[place - 1].start > start)
    {
        plan->edits[place] = plan->edits[place - 1];
        --place;
    }
    plan->edits[place] = (litryn_source_edit){
        .start = start, .delete_length = length, .insert = insert, .insert_length = count};
    ++plan->count;
    return LITRYN_OK;
}

typedef struct list_scan
{
    bool comma, spaced;
} list_scan;

static litryn_result scan_list(void *user, const unsigned char *bytes, size_t count)
{
    list_scan *l = user;
    for (size_t i = 0; i < count; ++i)
    {
        l->spaced |= l->comma && bytes[i] == ' ';
        l->comma = bytes[i] == ',';
    }
    return LITRYN_OK;
}

/* Whether a story's options separate with ", ": its `through:` list is spelled the same. */
bool litryn_publish_list_spaced(const litryn_source *source, litryn_u64 revision,
                                const litryn_publishing_story *t)
{
    list_scan l = {0};
    if (litryn_source_visit(source, revision, t->whole.start, t->whole.length, scan_list, &l) !=
        LITRYN_OK)
    {
        return true;
    }
    return l.spaced;
}

/* Whether a list value spelled at `origin` is in brackets: one item written alone is not
 * (LANGUAGE "Values"). */
bool litryn_publish_list_bracketed(const litryn_source *source, litryn_u64 revision,
                                   litryn_authored_origin origin)
{
    unsigned char open = 0;
    return origin.length &&
           litryn_source_copy(source, revision, origin.start, 1, &open) == LITRYN_OK && open == '[';
}

/* Name a frame in a story's `through:` list: after `after`'s entry, or first when `after` is
 * SIZE_MAX (LANGUAGE §4). `inserted` holds the spelling. A frame named alone gains brackets, and
 * `[]` becomes the new frame's name alone, as the editor writes a list of one (LANGUAGE
 * "Values"). */
static litryn_result route_insert(const litryn_publishing *p, size_t story, size_t after,
                                  const char *id, litryn_publishing_frame_plan *plan,
                                  litryn_spelling *inserted)
{
    const litryn_publishing_story *t = (const litryn_publishing_story *)p->stories.data + story;
    const litryn_publishing_frame *frames = p->frames.data;
    const bool bare = !litryn_publish_list_bracketed(p->source, p->revision, t->through);
    if (!t->through.length || (!bare && t->through.length < 2))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A frame named alone is an entry, though it may name no frame yet. */
    const bool empty =
        !bare && (t->first_frame == SIZE_MAX || t->first_frame >= p->source_frame_count);
    const bool spaced = litryn_publish_list_spaced(p->source, p->revision, t);
    size_t at;
    if (after != SIZE_MAX)
    {
        at = frames[after].listed.start + frames[after].listed.length;
        TRY(litryn_spelling_add(inserted, spaced ? ", " : ","));
        TRY(litryn_spelling_add(inserted, id));
        if (bare)
        {
            TRY(litryn_spelling_add(inserted, "]"));
        }
    }
    else
    {
        at = bare ? t->through.start : t->through.start + 1;
        if (bare)
        {
            TRY(litryn_spelling_add(inserted, "["));
        }
        TRY(litryn_spelling_add(inserted, id));
        if (!empty)
        {
            TRY(litryn_spelling_add(inserted, spaced ? ", " : ","));
        }
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(p->source, p->revision, t->through.start, t->through.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (empty && after == SIZE_MAX && t->through.length == 2)
    {
        return litryn_publish_frame_plan_add(plan, t->through.start, 2, inserted->bytes,
                                             inserted->length);
    }
    if (bare)
    {
        /* The other bracket: before the frame named alone, or after it. */
        TRY(after != SIZE_MAX ? litryn_publish_frame_plan_add(plan, t->through.start, 0, "[", 1)
                              : litryn_publish_frame_plan_add(
                                    plan, t->through.start + t->through.length, 0, "]", 1));
    }
    return litryn_publish_frame_plan_add(plan, at, 0, inserted->bytes, inserted->length);
}

litryn_result litryn_publish_frame_plan_finish(const litryn_publishing *p,
                                               litryn_publishing_frame_plan plan, char *bytes,
                                               size_t capacity, litryn_publishing_frame_plan *out)
{
    size_t total = 0;
    for (size_t i = 0; i < plan.count; ++i)
    {
        if (plan.edits[i].insert_length > capacity - total)
        {
            return LITRYN_ERROR_LIMIT;
        }
        total += plan.edits[i].insert_length;
    }
    TRY(litryn_publish_mutation_size(p->source, plan.edits, plan.count));
    total = 0;
    for (size_t i = 0; i < plan.count; ++i)
    {
        if (plan.edits[i].insert_length)
        {
            memcpy(bytes + total, plan.edits[i].insert, plan.edits[i].insert_length);
            plan.edits[i].insert = bytes + total;
            total += plan.edits[i].insert_length;
        }
    }
    *out = plan;
    return LITRYN_OK;
}

litryn_result litryn_publishing_frame_properties(const litryn_publishing *p,
                                                 const litryn_source *source, litryn_source_id id,
                                                 litryn_u64 revision, const char *object,
                                                 unsigned columns, bool balance, char *bytes,
                                                 size_t capacity, litryn_publishing_frame_plan *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !object || !bytes || !out ||
        !columns || columns > LITRYN_PUBLISHING_COLUMNS_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->frames, object);
    if (at == SIZE_MAX || at >= p->source_frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *frame = (const litryn_publishing_frame *)p->frames.data + at;
    if (frame->own_origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    litryn_publishing_frame proposed = *frame;
    proposed.columns = columns;
    if (!litryn_publish_geometry(&proposed))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_frame_plan plan = {0};
    char value[16];
    char missing[24];
    bool closing = false;
    if (frame->columns != columns)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, frame->columns_origin.start,
                                frame->columns_origin.length, litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (frame->columns_origin.length)
        {
            const int n = snprintf(value, sizeof(value), "%u", columns);
            if (n < 0 || (size_t)n >= sizeof(value))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_publish_frame_plan_add(&plan, frame->columns_origin.start,
                                              frame->columns_origin.length, value, (size_t)n));
        }
        else
        {
            /* It follows the frame's subject: before `)` when that is all the list holds. */
            size_t place = frame->own_origin.start + 1;
            TRY(litryn_publish_after_subject(source, revision, frame->own_origin, &place,
                                             &closing));
            const int n = snprintf(missing, sizeof(missing),
                                   closing ? ",columns:%u" : "columns:%u,", columns);
            if (n < 0 || (size_t)n >= sizeof(missing))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_publish_frame_plan_add(&plan, place, 0, missing, (size_t)n));
        }
    }
    char spelled[48];
    char both[sizeof(missing) + sizeof(spelled)];
    litryn_source_edit edit = {0};
    TRY(litryn_publish_balance_edit(p, source, revision, frame->own_origin, frame->column_balance,
                                    frame->balance_origin, frame->balance_binding, balance, spelled,
                                    sizeof(spelled), &edit));
    if (plan.count && edit.insert_length && !edit.delete_length && !plan.edits[0].delete_length &&
        plan.edits[0].start == edit.start)
    {
        /* Both are new options after the subject: one insertion, columns first. */
        const int n = snprintf(both, sizeof(both),
                               closing ? "%.*s,column-balance:true" : "%.*scolumn-balance:true,",
                               (int)plan.edits[0].insert_length, missing);
        if (n < 0 || (size_t)n >= sizeof(both))
        {
            return LITRYN_ERROR_LIMIT;
        }
        plan.edits[0].insert = both;
        plan.edits[0].insert_length = (size_t)n;
    }
    else if (edit.delete_length || edit.insert_length)
    {
        TRY(litryn_publish_frame_plan_add(&plan, edit.start, edit.delete_length, edit.insert,
                                          edit.insert_length));
    }
    return litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
}

/* A generated frame's name: `frame` and at most 20 digits, NUL-ended. */
#define FRAME_NAME_BYTES (sizeof("frame") + 20)

bool litryn_publish_object_id(const char *id)
{
    if (!id || !litryn_name_valid((const unsigned char *)id, strlen(id), false))
    {
        return false;
    }
    return strcmp(id, "none") && strcmp(id, "true") && strcmp(id, "false");
}

/* Node N of this graph from `#N`, or SIZE_MAX: how an object with no id is addressed. The
 * revision check of the request makes N current; it is never saved. A node drawn from a Lua
 * visual is named by nothing: no edit reaches the call's bytes through it (LANGUAGE §9). Nor
 * is a shape written in text: identically spelled ones share one owner, so its row names no one
 * site; it is edited in its text. */
size_t litryn_publish_node_number(const litryn_publishing *p, const char *key)
{
    if (key[0] != '#' || !key[1])
    {
        return SIZE_MAX;
    }
    size_t at = 0;
    for (const char *c = key + 1; *c; ++c)
    {
        if (*c < '0' || *c > '9' || at > p->nodes.length)
        {
            return SIZE_MAX;
        }
        at = at * 10 + (size_t)(*c - '0');
    }
    if (at >= p->nodes.length)
    {
        return SIZE_MAX;
    }
    const litryn_publishing_node *node = (const litryn_publishing_node *)p->nodes.data + at;
    const litryn_publishing_owner *owners = p->owners.data;
    return !node->generated && !(node->owner < p->owners.length && owners[node->owner].drawn[0])
               ? at
               : SIZE_MAX;
}

/* A drawn shape's or an image's row by its `#N` (neither has an id); anything else names
 * nothing. */
size_t litryn_publish_leaf_named(const litryn_publishing *p, litryn_publishing_node_kind kind,
                                 const char *key)
{
    const litryn_vector *rows = kind == LITRYN_PUBLISHING_NODE_IMAGE ? &p->images : &p->graphics;
    if (key[0] != '#')
    {
        return SIZE_MAX;
    }
    const size_t at = litryn_publish_node_number(p, key);
    const litryn_publishing_node *nodes = p->nodes.data;
    return at != SIZE_MAX && nodes[at].kind == kind && nodes[at].object < rows->length
               ? nodes[at].object
               : SIZE_MAX;
}

/* Page references include derived occurrences. Exact membership in the current
 * source-associated graph is required; the placement owner writes flow/N
 * as an authored flow plus occurrence, never the submitted derived ID. */
bool litryn_publish_mutation_page(const litryn_publishing *p, const char *id)
{
    if (!id || !id[0])
    {
        return false;
    }
    /* A blank page a break or a spread inserts is never written on (LANGUAGE §4 rule 7), and
     * another file of the book's page is written in that file (LANGUAGE §7). */
    const size_t at = litryn_publish_page_index(p, id);
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(p, at);
    return page && page->opening != LITRYN_PUBLISHING_PAGE_BLANK &&
           !litryn_publishing_page_origin(page, p->sequences.data).source_entry;
}

/* A new element shares the document's ids with text elements. A generated name must
 * also leave an unresolved reference alone. */
static bool element_available(const litryn_publishing *p, const char *name, bool generated)
{
    if (litryn_publishing_element_declared(p, name) ||
        litryn_semantic_find_label(&p->semantics, name))
    {
        return false;
    }
    litryn_semantic_records_cursor references = {0};
    const litryn_semantic_reference *ref;
    while (generated && (ref = litryn_semantic_next_reference(&p->semantics, &references)) != NULL)
    {
        if (!ref->url && !strcmp(ref->label, name))
        {
            return false;
        }
    }
    return true;
}

/* First free frame<N> at or after *counter. */
static void next_frame_name(const litryn_publishing *p, size_t *counter,
                            char name[FRAME_NAME_BYTES])
{
    for (;; ++*counter)
    {
        snprintf(name, FRAME_NAME_BYTES, "frame%zu", *counter);
        if (find(&p->frames, name) == SIZE_MAX && element_available(p, name, true))
        {
            ++*counter;
            return;
        }
    }
}

/* Construct the two records in separate storage. A frame's name may be arbitrarily
 * long and appears both on the page and in the story's thread. */
static litryn_result frame_records(const litryn_publishing *p,
                                   const litryn_publishing_frame_create *request, size_t story,
                                   size_t after, bool new_story, bool compact,
                                   char values[LITRYN_PUBLISHING_FRAME_LENGTHS][64],
                                   litryn_publishing_frame_plan *plan, litryn_spelling *thread,
                                   litryn_spelling *record)
{
    const char *eol = litryn_publish_declaration_newline(p);
    if (new_story)
    {
        TRY(litryn_spelling_add(thread, eol));
        TRY(litryn_spelling_add(thread, "\\story("));
        TRY(litryn_spelling_add(thread, request->story));
        TRY(litryn_spelling_add(thread, compact ? ",through:" : ", through: "));
        TRY(litryn_spelling_add(thread, request->id));
        TRY(litryn_spelling_add(thread, "){}"));
    }
    else
    {
        TRY(route_insert(p, story, after, request->id, plan, thread));
    }
    TRY(litryn_spelling_add(record, "\\frame("));
    TRY(litryn_spelling_add(record, eol));
    TRY(litryn_spelling_add(record, "  "));
    TRY(litryn_spelling_add(record, request->id));
    TRY(litryn_spelling_add(record, ","));
    TRY(litryn_spelling_add(record, eol));
    TRY(litryn_spelling_add(record, "  "));
    /* A frame style may change inset, gutter or columns. Then even the defaults
     * need to be written. */
    bool styled = false;
    for (size_t i = 0; i < p->styles.length && !styled; ++i)
    {
        styled = !strcmp(((const litryn_publishing_style *)p->styles.data)[i].for_command, "frame");
    }
    const char *names[] = {"x: ", "y: ", "width: ", "height: ", "inset: ", "gutter: "};
    bool leading = true;
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        const bool size = i == LITRYN_PUBLISHING_WIDTH || i == LITRYN_PUBLISHING_HEIGHT;
        const bool object = i == LITRYN_PUBLISHING_INSET || i == LITRYN_PUBLISHING_GUTTER;
        if (size || (object && styled) || request->lengths[i].absolute.numerator)
        {
            if (!leading)
            {
                TRY(litryn_spelling_add(record, ", "));
            }
            TRY(litryn_spelling_add(record, names[i]));
            TRY(litryn_spelling_add(record, values[i]));
            leading = false;
        }
    }
    if (request->columns != 1 || styled)
    {
        char columns[sizeof(", columns: ") + 20];
        snprintf(columns, sizeof(columns), ", columns: %u", request->columns);
        TRY(litryn_spelling_add(record, columns));
    }
    TRY(litryn_spelling_add(record, eol));
    return litryn_spelling_add(record, ")");
}

litryn_result litryn_publishing_create_frame(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision,
                                             const litryn_publishing_frame_create *request,
                                             char *bytes, size_t capacity,
                                             litryn_publishing_frame_plan *out, bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !request || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Names a request leaves NULL are empty; an automatic frame and its new story are named
     * `frameN` and `storyN`, the first free. */
    litryn_publishing_frame_create generated = *request;
    generated.id = generated.id ? generated.id : "";
    generated.page = generated.page ? generated.page : "";
    generated.story = generated.story ? generated.story : "";
    generated.after = generated.after ? generated.after : "";
    request = &generated;
    char frame_name[FRAME_NAME_BYTES];
    char story_name[sizeof("story") + 20];
    if (!generated.id[0])
    {
        size_t counter = 1;
        next_frame_name(p, &counter, frame_name);
        generated.id = frame_name;
    }
    const bool new_story = !generated.story[0];
    if (new_story)
    {
        if (generated.after[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 1;; ++i)
        {
            snprintf(story_name, sizeof(story_name), "story%zu", i);
            if (strcmp(generated.id, story_name) && find(&p->stories, story_name) == SIZE_MAX &&
                element_available(p, story_name, true))
            {
                break;
            }
        }
        generated.story = story_name;
    }
    if (!litryn_publish_object_id(request->id) || !litryn_publish_mutation_page(p, request->page) ||
        !litryn_publish_object_id(request->story) ||
        (request->after[0] && !litryn_publish_object_id(request->after)) ||
        find(&p->frames, request->id) != SIZE_MAX || !element_available(p, request->id, false))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t story = find(&p->stories, request->story);
    const size_t after = request->after[0] ? find(&p->frames, request->after) : SIZE_MAX;
    const litryn_publishing_frame *frames = p->frames.data;
    /* A story of another file of the book is threaded in that file (LANGUAGE §7). */
    if ((!new_story &&
         (!litryn_publish_declared_story(p, story) ||
          ((const litryn_publishing_story *)p->stories.data)[story].text.source_entry)) ||
        (request->after[0] && (after >= p->source_frame_count || frames[after].story != story)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_story *stories = p->stories.data;
    const size_t target_page = litryn_publish_page_index(p, request->page);
    const litryn_publishing_page *target = litryn_publishing_page_definition_at(p, target_page);
    if (target->sequence != SIZE_MAX && !new_story && stories[story].sequence == target->sequence)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_frame f = {.own_id = "",
                                 .own_page_id = "",
                                 .story_id = "",
                                 .next_id = "",
                                 .shape_id = "",
                                 .columns = request->columns};
    memcpy(f.lengths, request->lengths, sizeof(f.lengths));
    if (!f.columns || f.columns > LITRYN_PUBLISHING_COLUMNS_MAX ||
        request->unit >= LITRYN_PUBLISHING_UNIT_COUNT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char values[LITRYN_PUBLISHING_FRAME_LENGTHS][64];
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        const litryn_quantity_length value = f.lengths[i];
        if (!litryn_quantity_is_valid(
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = value}) ||
            (value.absolute.negative && i != LITRYN_PUBLISHING_X && i != LITRYN_PUBLISHING_Y) ||
            value.em.numerator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        int n = litryn_publish_length_text(values[i], sizeof(values[i]), "",
                                           value.absolute.negative, value.absolute.numerator,
                                           value.absolute.denominator, request->unit);
        if (n < 0 || (size_t)n >= sizeof(values[i]))
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    if (!litryn_publish_geometry(&f))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_frame_plan plan = {0};
    litryn_spelling thread;
    litryn_spelling record;
    litryn_spelling formatted;
    litryn_spelling_init(&thread, p->allocator);
    litryn_spelling_init(&record, p->allocator);
    litryn_spelling_init(&formatted, p->allocator);
    litryn_vector placed = {0};
    litryn_result r = frame_records(p, request, story, after, new_story, compact, values, &plan,
                                    &thread, &record);
    if (r == LITRYN_OK && compact)
    {
        r = litryn_publish_format_options(record.bytes, record.length,
                                          litryn_publish_declaration_newline(p), true, &formatted);
    }
    const litryn_spelling *frame = compact ? &formatted : &record;
    size_t placed_start = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&placed, p->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publish_object_insertion(p, target_page, frame->bytes, frame->length, &placed,
                                            &placed_start);
    }
    if (r == LITRYN_OK && new_story)
    {
        /* One insertion when the page body closes the last declaration. */
        r = placed_start == p->frames_close
                ? litryn_publish_put(&placed, thread.bytes, thread.length)
                : litryn_publish_frame_plan_add(&plan, p->frames_close, 0, thread.bytes,
                                                thread.length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publish_frame_plan_add(&plan, placed_start, 0, placed.data, placed.length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
    }
    litryn_vector_destroy(&placed);
    litryn_spelling_destroy(&formatted);
    litryn_spelling_destroy(&record);
    litryn_spelling_destroy(&thread);
    return r;
}

/* A length as a style's value: whole points as `Npt`, otherwise in inches. */
static int style_length(char *out, size_t size, litryn_quantity_length length)
{
    const litryn_u64 numerator = length.absolute.numerator;
    const litryn_u64 denominator = length.absolute.denominator;
    if (numerator <= UINT64_MAX / 72 && numerator * 72 % denominator == 0)
    {
        return snprintf(out, size, "%llupt", (unsigned long long)(numerator * 72 / denominator));
    }
    return litryn_publish_inches(out, size, "", false, numerator, denominator);
}

static const litryn_publishing_style *direct_style(const litryn_publishing *p, const char *style)
{
    if (!litryn_publish_object_id(style))
    {
        return NULL;
    }
    const size_t at = find(&p->styles, style);
    if (at == SIZE_MAX)
    {
        return NULL;
    }
    const litryn_publishing_style *row = (const litryn_publishing_style *)p->styles.data + at;
    const litryn_authored_origin call = row->declaration;
    const litryn_authored_origin name = row->name_origin;
    if (row->library || row->for_command[0] || call.source_entry || name.source_entry ||
        name.length != strlen(style) || name.start < call.start || name.length > call.length ||
        name.start - call.start > call.length - name.length)
    {
        return NULL;
    }
    return row;
}

litryn_result litryn_publishing_delete_style(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision, const char *style,
                                             litryn_source_edit *out)
{
    if (!out || !litryn_publish_mutation_source(p, source, id, revision))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *row = direct_style(p, style);
    if (!row || !row->references_known || row->name_references)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin call = row->declaration;
    litryn_source_edit edit = {.start = call.start, .delete_length = call.length};
    /* Take one complete line ending only for a call on its own line. Keep all other trivia. */
    const size_t end = call.start + call.length;
    const size_t length = litryn_source_length(source);
    if (end < length)
    {
        unsigned char before = '\n';
        unsigned char after[2] = {0};
        if (call.start)
        {
            TRY(litryn_source_copy(source, revision, call.start - 1, 1, &before));
        }
        TRY(litryn_source_copy(source, revision, end, length - end >= 2 ? 2 : 1, after));
        if ((before == '\n' || before == '\r') && (after[0] == '\n' || after[0] == '\r'))
        {
            edit.delete_length += after[0] == '\r' && after[1] == '\n' ? 2 : 1;
        }
    }
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    *out = edit;
    return LITRYN_OK;
}

/* Only the name changes. A selector would apply a second default to the same elements,
 * so it cannot be copied this way. Keep even trailing comments with the original by putting
 * the copy immediately before it. */
litryn_result litryn_publishing_duplicate_style(const litryn_publishing *p,
                                                const litryn_source *source, litryn_source_id id,
                                                litryn_u64 revision, const char *style, char *bytes,
                                                size_t capacity, litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *row = direct_style(p, style);
    if (!row)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin call = row->declaration;
    const litryn_authored_origin name = row->name_origin;
    size_t number;
    TRY(litryn_publish_style_copy_number(p, style, &number));
    char suffix[30];
    const int written = snprintf(suffix, sizeof(suffix), "-%zu", number);
    const char *newline = litryn_publish_declaration_newline(p);
    const size_t end = strlen(newline);
    if (written <= 0 || (size_t)written >= sizeof(suffix) || capacity < (size_t)written + end ||
        call.length > capacity - (size_t)written - end)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t split = name.start - call.start + name.length;
    const litryn_source_edit edit = {
        .start = call.start, .insert = bytes, .insert_length = call.length + (size_t)written + end};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    TRY(litryn_source_copy(source, revision, call.start, split, bytes));
    if (memcmp(bytes + split - name.length, style, name.length))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    memcpy(bytes + split, suffix, (size_t)written);
    TRY(litryn_source_copy(source, revision, call.start + split, call.length - split,
                           bytes + split + written));
    memcpy(bytes + call.length + written, newline, end);
    *out = edit;
    return LITRYN_OK;
}

litryn_result litryn_publishing_style_declare(const litryn_publishing *p,
                                              const litryn_source *source, litryn_source_id id,
                                              litryn_u64 revision, const char *style,
                                              const char *declaration, size_t length, char *bytes,
                                              size_t capacity, litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !style || !declaration ||
        !bytes || !out || !litryn_publish_object_id(style) || find(&p->styles, style) != SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_publish_declaration_edit(p, source, revision, declaration, length, bytes,
                                           capacity, out);
}

/* `\\style(id, …)` for a new style's values, unformatted, appended to `out`: its language quoted
 * as a property's text is, never interpreted as source, and normalized as typography reads it. */
static litryn_result create_style_spelling(const litryn_publishing *p, const char *style,
                                           const litryn_publishing_style_values *values,
                                           const litryn_quantity_length *const *lengths,
                                           litryn_spelling *out)
{
    static const char *const names[] = {
        "font-size",   "language",     "font-weight",    "italic",  "leading", "space-before",
        "space-after", "break-before", "keep-with-next", "orphans", "widows"};
    const unsigned w = values->written;
    const char *eol = litryn_publish_declaration_newline(p);
    TRY(litryn_spelling_add(out, eol));
    TRY(litryn_spelling_add(out, "\\style("));
    TRY(litryn_spelling_add(out, style));
    for (size_t k = 0; k < LITRYN_PUBLISHING_STYLE_VALUE_COUNT; ++k)
    {
        if (!(w & (1u << k)))
        {
            continue;
        }
        TRY(litryn_spelling_add(out, ","));
        TRY(litryn_spelling_add(out, names[k]));
        TRY(litryn_spelling_add(out, ":"));
        if (k == LITRYN_PUBLISHING_STYLE_LANGUAGE)
        {
            const size_t at = out->length;
            TRY(litryn_spelling_append(out, values->language, values->language_length));
            if (!litryn_presentation_language((unsigned char *)out->bytes + at,
                                              values->language_length))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* Letters, digits and hyphens alone: quoted, nothing in it needs an escape. */
            char *quoted;
            TRY(litryn_spelling_extend(out, 2, &quoted));
            memmove(out->bytes + at + 1, out->bytes + at, values->language_length);
            out->bytes[at] = '"';
            out->bytes[at + 1 + values->language_length] = '"';
            continue;
        }
        char text[96];
        const int v =
            k == LITRYN_PUBLISHING_STYLE_WEIGHT ? snprintf(text, sizeof(text), "%u", values->weight)
            : k == LITRYN_PUBLISHING_STYLE_ITALIC
                ? snprintf(text, sizeof(text), "%s", values->italic ? "true" : "false")
            : k == LITRYN_PUBLISHING_STYLE_BREAK_BEFORE
                ? snprintf(text, sizeof(text), "%s", paragraph_break_names[values->break_before])
            : k == LITRYN_PUBLISHING_STYLE_KEEP_WITH_NEXT
                ? snprintf(text, sizeof(text), "%u", values->keep_with_next)
            : k == LITRYN_PUBLISHING_STYLE_ORPHANS
                ? snprintf(text, sizeof(text), "%u", values->orphans)
            : k == LITRYN_PUBLISHING_STYLE_WIDOWS
                ? snprintf(text, sizeof(text), "%u", values->widows)
                : style_length(text, sizeof(text), *lengths[k]);
        if (v < 0 || (size_t)v >= sizeof(text))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_spelling_append(out, text, (size_t)v));
    }
    const char *composition = values->composition ? values->composition : "";
    TRY(litryn_spelling_add(out, *composition ? "," : ""));
    TRY(litryn_spelling_add(out, composition));
    TRY(litryn_spelling_add(out, ")"));
    return litryn_spelling_add(out, eol);
}

litryn_result litryn_publishing_create_style(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision, const char *style,
                                             const litryn_publishing_style_values *values,
                                             char *bytes, size_t capacity, litryn_source_edit *out,
                                             bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !style || !values || !bytes ||
        !out || values->written >= 1u << LITRYN_PUBLISHING_STYLE_VALUE_COUNT ||
        !litryn_publish_object_id(style) || find(&p->styles, style) != SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned w = values->written;
    const litryn_quantity_length *lengths[] = {
        [LITRYN_PUBLISHING_STYLE_SIZE] = &values->size,
        [LITRYN_PUBLISHING_STYLE_LEADING] = &values->leading,
        [LITRYN_PUBLISHING_STYLE_SPACE_BEFORE] = &values->space_before,
        [LITRYN_PUBLISHING_STYLE_SPACE_AFTER] = &values->space_after};
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        if (!lengths[k] || !(w & (1u << k)))
        {
            continue;
        }
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = *lengths[k]};
        if (!litryn_quantity_is_valid(q) || lengths[k]->absolute.negative ||
            lengths[k]->em.numerator ||
            (!lengths[k]->absolute.numerator && k != LITRYN_PUBLISHING_STYLE_SPACE_BEFORE &&
             k != LITRYN_PUBLISHING_STYLE_SPACE_AFTER))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t language_length = values->language_length;
    if (((w & (1u << LITRYN_PUBLISHING_STYLE_WEIGHT)) &&
         (values->weight < 1 || values->weight > 1000)) ||
        ((w & (1u << LITRYN_PUBLISHING_STYLE_BREAK_BEFORE)) &&
         (values->break_before >= PARAGRAPH_BREAKS ||
          (values->break_before >= 4 && !p->binding))) ||
        values->orphans > 8 || values->widows > 8 ||
        ((w & (1u << LITRYN_PUBLISHING_STYLE_LANGUAGE)) &&
         (!values->language || !language_length ||
          !litryn_presentation_valid_text(values->language, language_length, true, NULL))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The declaration, however long its language's tag, staged before it is the caller's. */
    litryn_spelling encoded;
    litryn_spelling formatted;
    litryn_spelling_init(&encoded, p->allocator);
    litryn_spelling_init(&formatted, p->allocator);
    litryn_result r = create_style_spelling(p, style, values, lengths, &encoded);
    const char *eol = litryn_publish_declaration_newline(p);
    r = r == LITRYN_OK
            ? litryn_publish_format_options(encoded.bytes, encoded.length, eol, compact, &formatted)
            : r;
    const litryn_source_edit edit = {
        .start = p->frames_close, .insert = bytes, .insert_length = formatted.length};
    if (r == LITRYN_OK && formatted.length > capacity)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    r = r == LITRYN_OK ? litryn_publish_mutation_size(source, &edit, 1) : r;
    if (r == LITRYN_OK)
    {
        memcpy(bytes, formatted.bytes, formatted.length);
        *out = edit;
    }
    litryn_spelling_destroy(&encoded);
    litryn_spelling_destroy(&formatted);
    return r;
}

/* A new page takes its reference page's decorations, header and footer as written, each after a
 * comma: `, decorations: …`. */
static litryn_result copy_page_paint(const litryn_publishing *p, const litryn_publishing_page *page,
                                     char *text, size_t capacity, size_t *used)
{
    const struct
    {
        const char *prefix;
        litryn_authored_origin value;
    } options[] = {{", decorations: ", page->decorations_origin},
                   {", header: ", page->margin_text_origins[0]},
                   {", footer: ", page->margin_text_origins[1]}};

    for (size_t k = 0; k < sizeof(options) / sizeof(*options); ++k)
    {
        const litryn_authored_origin value = options[k].value;
        if (!value.length)
        {
            continue;
        }
        if (value.source_entry)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Written in another file of the book. */
        }
        const size_t prefix = strlen(options[k].prefix);
        if (*used + prefix + value.length >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        memcpy(text + *used, options[k].prefix, prefix);
        *used += prefix;
        TRY(litryn_source_copy(p->source, p->revision, value.start, value.length,
                               (unsigned char *)text + *used));
        *used += value.length;
    }
    return LITRYN_OK;
}

static litryn_result new_page(const litryn_publishing *p, const litryn_publishing_page *page,
                              bool compact, char *text, size_t capacity, size_t *used);

litryn_result litryn_publishing_create_page(const litryn_publishing *p, const litryn_source *source,
                                            litryn_source_id id, litryn_u64 revision,
                                            const char *reference, char *bytes, size_t capacity,
                                            litryn_publishing_frame_plan *out, bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !reference || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A new designed page follows the last declaration, with the reference page's paper; a
     * generated page's is its paginate's, and it has no decorations, header or footer of its own to
     * copy. */
    const size_t at = litryn_publish_page_index(p, reference);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(p, at);
    char encoded[4096];
    size_t used = 0;
    TRY(new_page(p, page, compact, encoded, sizeof(encoded), &used));
    litryn_publishing_frame_plan plan = {0};
    TRY(litryn_publish_frame_plan_add(&plan, p->frames_close, 0, encoded, used));
    return litryn_publish_frame_plan_finish(p, plan, bytes, capacity, out);
}

size_t litryn_publishing_thread_tail(const litryn_publishing_view *view, const char *frame)
{
    if (!view || !frame)
    {
        return SIZE_MAX;
    }
    size_t at = SIZE_MAX;
    for (size_t i = 0; i < view->source_frame_count; ++i)
    {
        if (!strcmp(litryn_publishing_frame_at(view->order, i).id, frame))
        {
            at = i;
            break;
        }
    }
    /* The graph refuses cycles; the step bound keeps this walk bounded regardless. */
    for (size_t step = 0; at != SIZE_MAX && step <= view->source_frame_count; ++step)
    {
        if (!litryn_publishing_frame_at(view->order, at).definition->next_id[0])
        {
            return at;
        }
        at = litryn_publishing_frame_at(view->order, at).next;
    }
    return SIZE_MAX;
}

static litryn_result extend_length(char *text, size_t capacity, size_t *used, const char *prefix,
                                   litryn_quantity_length value)
{
    if (value.em.numerator || value.absolute.negative)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const int n = litryn_publish_inches(text + *used, capacity - *used, prefix, false,
                                        value.absolute.numerator, value.absolute.denominator);
    if (n < 0 || (size_t)n >= capacity - *used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *used += (size_t)n;
    return LITRYN_OK;
}

/* A page's bleed as a new page copies it: each edge where it is not what the document gives a
 * page on that side, one length when every edge differs alike, else a record of those edges. */
static litryn_result extend_bleed(const litryn_publishing *p, char *text, size_t capacity,
                                  size_t *used, const litryn_publishing_page *page)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_publishing_edges *levels[] = {&p->document_bleed};
    litryn_quantity_length inherited[4];
    litryn_publish_edges_for(levels, 1, page->side, zero, inherited);
    bool differs[4];
    size_t count = 0;
    size_t first = 4;
    for (size_t k = 0; k < 4; ++k)
    {
        differs[k] = !same_length(page->paper->bleed[k], inherited[k]);
        first = differs[k] && first == 4 ? k : first;
        count += differs[k];
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    bool uniform = count == 4;
    for (size_t k = 1; uniform && k < 4; ++k)
    {
        uniform = same_length(page->paper->bleed[k], page->paper->bleed[0]);
    }
    if (uniform)
    {
        return extend_length(text, capacity, used, ", bleed: ", page->paper->bleed[0]);
    }
    static const char *const edges[4] = {"top: ", "right: ", "bottom: ", "left: "};
    for (size_t k = first; k < 4; ++k)
    {
        if (differs[k])
        {
            char prefix[24];
            snprintf(prefix, sizeof(prefix), "%s%s", k == first ? ", bleed: (" : ", ", edges[k]);
            TRY(extend_length(text, capacity, used, prefix, page->paper->bleed[k]));
        }
    }
    if (*used + 1 >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    text[(*used)++] = ')';
    text[*used] = 0;
    return LITRYN_OK;
}

/* A new page with no id (LANGUAGE §3: nothing names it) on the reference page's paper, its
 * declaration whole in text: its width and height where they are not what a page takes (the
 * document's paper, else A4), its bleed where it is not the document's,
 * and its decorations, header and footer as written. Without one of them it has no options. */
static litryn_result new_page(const litryn_publishing *p, const litryn_publishing_page *page,
                              bool compact, char *text, size_t capacity, size_t *used)
{
    const char *eol = litryn_publish_declaration_newline(p);
    int n = snprintf(text, capacity, "%s\\page(", eol);
    if (n < 0 || (size_t)n >= capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t open = (size_t)n;
    *used = open;
    if (!same_length(page->paper->width, p->document_width))
    {
        TRY(extend_length(text, capacity, used, ", width: ", page->paper->width));
    }
    if (!same_length(page->paper->height, p->document_height))
    {
        TRY(extend_length(text, capacity, used, ", height: ", page->paper->height));
    }
    TRY(extend_bleed(p, text, capacity, used, page));
    TRY(copy_page_paint(p, page, text, capacity, used));
    if (*used == open)
    {
        text[--*used] = 0; /* No options: no list. */
    }
    else
    {
        /* Each option was written after `, `: the first stands right after the bracket. */
        memmove(text + open, text + open + 2, *used - open - 2);
        *used -= 2;
        if (*used + 1 >= capacity)
        {
            return LITRYN_ERROR_LIMIT;
        }
        text[(*used)++] = ')';
        text[*used] = 0;
    }
    if (compact)
    {
        TRY(litryn_publish_format_generated_options(p->allocator, text, *used, capacity, eol, true,
                                                    used));
    }
    return LITRYN_OK;
}

/* A new page for Extend, its declaration appended to out. */
static litryn_result extend_page(const litryn_publishing *p, const litryn_publishing_page *page,
                                 bool compact, litryn_vector *out)
{
    char text[4096];
    size_t used = 0;
    TRY(new_page(p, page, compact, text, sizeof(text), &used));
    return litryn_vector_append(out, text, used);
}

static litryn_result copied_byte(copied_value *v, char c)
{
    const bool white = c == ' ' || c == '\t' || c == '\r' || c == '\n';
    if (!v->quoted && white)
    {
        v->space = true;
        return LITRYN_OK;
    }
    if (v->space && !v->quoted)
    {
        const bool tight = v->last == '(' || c == ')' || c == ']' || v->last == '[' ||
                           (v->compact && (v->last == ',' || v->last == ':' || c == ','));
        if (!tight)
        {
            TRY(litryn_vector_append(v->out, " ", 1));
        }
    }
    v->space = false;
    if (v->quoted)
    {
        v->quoted = v->escaped || c != '"';
        v->escaped = !v->escaped && c == '\\';
    }
    else
    {
        v->quoted = c == '"';
    }
    v->last = c;
    return litryn_vector_append(v->out, &c, 1);
}

static litryn_result copied_chunk(void *user, const unsigned char *bytes, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(copied_byte(user, (char)bytes[i]));
    }
    return LITRYN_OK;
}

static litryn_result copied_option(const litryn_publishing *p, litryn_authored_origin value,
                                   const char *name, bool compact, const char *eol,
                                   litryn_vector *out)
{
    if (!value.length)
    {
        return LITRYN_OK;
    }
    if (value.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(p->source, p->revision, value.start, value.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(out, ",", 1));
    if (!compact)
    {
        TRY(litryn_vector_append(out, eol, strlen(eol)));
        TRY(litryn_vector_append(out, "  ", 2));
    }
    TRY(litryn_vector_append(out, name, strlen(name)));
    TRY(litryn_vector_append(out, compact ? ":" : ": ", compact ? 1 : 2));
    copied_value v = {.out = out, .compact = compact, .last = '('};
    return litryn_source_visit(p->source, p->revision, value.start, value.length, copied_chunk, &v);
}

/* The new frame's paint as the tail writes it (LANGUAGE §5): its own fill, stroke, corner,
 * overprint and column rule, and its object style, which brings whatever the frame takes from
 * it; a value the tail takes from its style is that style's, so it is not written again. */
static litryn_result extend_paint(const litryn_publishing *p, const litryn_publishing_frame *tail,
                                  bool compact, const char *eol, litryn_vector *out)
{
    if (tail->paint_box)
    {
        const litryn_publishing_graphic *g =
            (const litryn_publishing_graphic *)p->frame_paints.data + tail->paint_box - 1;
        TRY(copied_option(p, g->color_value, "fill", compact, eol, out));
        TRY(copied_option(p, g->stroke_value, "stroke", compact, eol, out));
        TRY(copied_option(p, parts_of(p, g).corner->value, "corner", compact, eol, out));
        TRY(copied_option(p, g->overprint_value, "overprint", compact, eol, out));
    }
    TRY(copied_option(p, tail->rule_value, "column-rule", compact, eol, out));
    return copied_option(p, tail->style_value, "style", compact, eol, out);
}

static litryn_result extend_frame(const litryn_publishing *p, const litryn_publishing_frame *tail,
                                  const char *name, bool compact, litryn_vector *out)
{
    char text[1024];
    const char *eol = litryn_publish_declaration_newline(p);
    int n = snprintf(text, sizeof(text), "\\frame(%s  %s,%s  ", eol, name, eol);
    if (n < 0 || (size_t)n >= sizeof(text))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t used = (size_t)n;
    /* Its box: x and y where not 0in, then its size; then the inset, gutter, columns and balance
     * the tail writes itself, since its style and the `for:` styles give the new frame theirs. */
    static const char *const names[] = {"x: ", "y: ", "width: ", "height: ", "inset: ", "gutter: "};
    bool first = true;
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        const bool place = i == LITRYN_PUBLISHING_X || i == LITRYN_PUBLISHING_Y;
        const bool size = i == LITRYN_PUBLISHING_WIDTH || i == LITRYN_PUBLISHING_HEIGHT;
        if (size || (place && tail->lengths[i].absolute.numerator) ||
            (!place && tail->origins[i].length))
        {
            char prefix[16];
            snprintf(prefix, sizeof(prefix), "%s%s", first ? "" : ", ", names[i]);
            TRY(extend_length(text, sizeof(text), &used, prefix, tail->lengths[i]));
            first = false;
        }
    }
    if (tail->columns_origin.length)
    {
        n = snprintf(text + used, sizeof(text) - used, ", columns: %u", tail->columns);
        if (n < 0 || (size_t)n >= sizeof(text) - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    if (tail->column_balance)
    {
        n = snprintf(text + used, sizeof(text) - used, ", column-balance: true");
        if (n < 0 || (size_t)n >= sizeof(text) - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    n = snprintf(text + used, sizeof(text) - used, "%s)", eol);
    if (n < 0 || (size_t)n >= sizeof(text) - used)
    {
        return LITRYN_ERROR_LIMIT;
    }
    used += (size_t)n;
    if (compact)
    {
        TRY(litryn_publish_format_generated_options(p->allocator, text, used, sizeof(text), eol,
                                                    true, &used));
    }
    /* Its copied paint goes before the closing bracket: compact right after the last option,
     * readable each on its own line. */
    const size_t close = compact ? 1 : strlen(eol) + 1;
    if (used < close || text[used - 1] != ')')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector record = {0};
    litryn_result r = litryn_vector_init(&record, out->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&record, text, used - close);
    }
    if (r == LITRYN_OK)
    {
        r = extend_paint(p, tail, compact, eol, &record);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&record, text + used - close, close);
    }
    /* The new page's whole body: the frame is its only child, indented a step. */
    const size_t newline = strlen(eol);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(out, "{", 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(out, eol, newline);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(out, "  ", 2);
    }
    const char *bytes = record.data;
    for (size_t i = 0, from = 0; r == LITRYN_OK && i <= record.length; ++i)
    {
        const bool line = i + newline <= record.length && !memcmp(bytes + i, eol, newline);
        if (!line && i < record.length)
        {
            continue;
        }
        r = litryn_vector_append(out, bytes + from, i - from);
        if (r == LITRYN_OK && line)
        {
            r = litryn_vector_append(out, eol, newline);
            r = r == LITRYN_OK ? litryn_vector_append(out, "  ", 2) : r;
            i += newline - 1;
            from = i + 1;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(out, eol, newline);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(out, "}", 1);
    }
    litryn_vector_destroy(&record);
    return r;
}

static litryn_result extend_declarations(const litryn_publishing *p,
                                         const litryn_publishing_page *page,
                                         const litryn_publishing_frame *tail, unsigned count,
                                         bool compact, char *route, size_t route_capacity,
                                         litryn_vector *pages)
{
    /* Frames are named up front; the story's `through:` lists them after the tail. */
    char names[LITRYN_PUBLISHING_EXTEND_PAGES][FRAME_NAME_BYTES];
    size_t frame_counter = 1;
    for (unsigned i = 0; i < count; ++i)
    {
        next_frame_name(p, &frame_counter, names[i]);
    }
    for (unsigned i = 0; i < count; ++i)
    {
        TRY(extend_page(p, page, compact, pages));
        TRY(extend_frame(p, tail, names[i], compact, pages));
    }
    size_t used = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        const bool spaced = litryn_publish_list_spaced(
            p->source, p->revision, (const litryn_publishing_story *)p->stories.data + tail->story);
        const int n =
            snprintf(route + used, route_capacity - used, spaced ? ", %s" : ",%s", names[i]);
        if (n < 0 || (size_t)n >= route_capacity - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += (size_t)n;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_extend_thread(litryn_allocator allocator,
                                              const litryn_publishing *p,
                                              const litryn_source *source, litryn_source_id id,
                                              litryn_u64 revision, const char *tail_id,
                                              unsigned count, bool compact,
                                              litryn_publishing_extend_plan *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !tail_id || !out || !count ||
        count > LITRYN_PUBLISHING_EXTEND_PAGES)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = find(&p->frames, tail_id);
    if (at == SIZE_MAX || at >= p->source_frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *tail = (const litryn_publishing_frame *)p->frames.data + at;
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(p, tail->own_page);
    const litryn_publishing_story *story =
        (const litryn_publishing_story *)p->stories.data + tail->story;
    /* A frame holding its own text has no list to extend. In a book (LANGUAGE §7) the page
     * copied, the list written and the frame ending it are the session's own file's bytes, else
     * they are edited in their own file's session. */
    if (tail->next_id[0] || tail->generated || page->sequence != SIZE_MAX ||
        story->sequence != SIZE_MAX || story->own || tail->own_origin.source_entry ||
        tail->listed.source_entry || story->through.source_entry || page->declaration.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    litryn_vector pages = {0};
    litryn_publishing_extend_plan plan = {0};
    litryn_result r = litryn_vector_init(&pages, allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&plan.bytes, allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&plan.edits, allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
    }
    char route[LITRYN_PUBLISHING_EXTEND_PAGES * (FRAME_NAME_BYTES + 2) + 2] = {0};
    if (r == LITRYN_OK)
    {
        r = extend_declarations(p, page, tail, count, compact, route, sizeof(route), &pages);
    }
    const litryn_publishing_story *owner =
        (const litryn_publishing_story *)p->stories.data + tail->story;
    if (r == LITRYN_OK && (!tail->listed.length || !owner->through.length))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        comment_scan scan = {0};
        r = litryn_source_visit(source, revision, owner->through.start, owner->through.length,
                                litryn_publish_scan_comment, &scan);
        r = r == LITRYN_OK && scan.found ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    /* A frame named alone gains brackets around it and the new ones (LANGUAGE "Values"). */
    const bool bare =
        r == LITRYN_OK && !litryn_publish_list_bracketed(source, revision, owner->through);
    if (bare && strlen(route) + 1 < sizeof(route))
    {
        route[strlen(route)] = ']';
    }
    else if (bare)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    const size_t route_length = strlen(route);
    if (r == LITRYN_OK)
    {
        /* One reservation, so every edit may borrow stable plan storage. */
        r = litryn_vector_reserve(&plan.bytes, route_length + pages.length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&plan.bytes, route, route_length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&plan.bytes, pages.data, pages.length);
    }
    if (r == LITRYN_OK)
    {
        const char *base = plan.bytes.data;
        /* The new frames join the story's list after the tail; the pages follow the tail's. */
        const litryn_source_edit route_edit = {.start = tail->listed.start + tail->listed.length,
                                               .insert = base,
                                               .insert_length = route_length};
        const litryn_source_edit page_edit = {.start = page->declaration.start +
                                                       page->declaration.length,
                                              .insert = base + route_length,
                                              .insert_length = pages.length};
        const bool route_first = route_edit.start <= page_edit.start;
        litryn_source_edit edits[3] = {route_first ? route_edit : page_edit,
                                       route_first ? page_edit : route_edit};
        size_t made = 2;
        if (bare)
        {
            /* Its opening bracket, before the frame and so before the route's edit. */
            const litryn_source_edit open = {
                .start = owner->through.start, .insert = "[", .insert_length = 1};
            size_t slot = made++;
            while (slot && edits[slot - 1].start > open.start)
            {
                edits[slot] = edits[slot - 1];
                --slot;
            }
            edits[slot] = open;
        }
        r = litryn_publish_mutation_size(source, edits, made);
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&plan.edits, edits, made);
        }
    }
    litryn_vector_destroy(&pages);
    if (r != LITRYN_OK)
    {
        litryn_publishing_extend_plan_destroy(&plan);
        return r;
    }
    *out = plan;
    return LITRYN_OK;
}

void litryn_publishing_extend_plan_destroy(litryn_publishing_extend_plan *plan)
{
    if (plan)
    {
        litryn_vector_destroy(&plan->edits);
        litryn_vector_destroy(&plan->bytes);
    }
}

/* A declaration is removed with one adjacent line ending: the one before it when
 * it ends its line (the inverse of insertion after the previous declaration), else
 * the one after it when it begins its line. Other bytes on its line never join a
 * comment line. */
litryn_result litryn_publish_removal(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin declaration,
                                     litryn_authored_origin *out)
{
    const size_t length = litryn_source_length(source);
    const size_t end = declaration.start + declaration.length;
    /* A nested declaration's indentation goes with it, or a blank line would remain. */
    size_t indent = 0;
    char byte = 0;
    while (indent < declaration.start)
    {
        TRY(litryn_source_copy(source, revision, declaration.start - indent - 1, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++indent;
    }
    const size_t start = declaration.start - indent;
    char before[2] = {0};
    char after[2] = {0};
    const size_t lead = start < 2 ? start : 2;
    const size_t tail = length - end < 2 ? length - end : 2;
    TRY(litryn_source_copy(source, revision, start - lead, lead, before + 2 - lead));
    TRY(litryn_source_copy(source, revision, end, tail, after));
    const size_t preceding = before[1] != '\n' ? 0 : before[0] == '\r' ? 2 : 1;
    const size_t following = after[0] == '\n' ? 1 : after[0] == '\r' && after[1] == '\n' ? 2 : 0;
    *out = declaration;
    if (preceding && (following || end == length))
    {
        out->start = start - preceding;
        out->length = declaration.length + indent + preceding;
    }
    else if (following && !start)
    {
        out->start = start;
        out->length = declaration.length + indent + following;
    }
    return LITRYN_OK;
}

/* How source writes a byte in a quoted string (LANGUAGE §12): `"`, `\`, newline and tab escaped,
 * "" for a control byte it cannot write, NULL for the byte itself. */
static const char *string_escape(char c)
{
    return c == '"'                  ? "\\\""
           : c == '\\'               ? "\\\\"
           : c == '\n'               ? "\\n"
           : c == '\t'               ? "\\t"
           : (unsigned char)c < 0x20 ? ""
                                     : NULL;
}

/* A string as source writes it: quoted, with `"`, `\`, newline and tab escaped (LANGUAGE §12),
 * appended to `out` whole, however long. */
litryn_result litryn_publish_quoted_spelling(litryn_spelling *out, const char *value, size_t length)
{
    TRY(litryn_spelling_append(out, "\"", 1));
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const char *escape = string_escape(value[i]);
        if (escape && !escape[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (escape)
        {
            TRY(litryn_spelling_append(out, value + from, i - from));
            TRY(litryn_spelling_append(out, escape, 2));
            from = i + 1;
        }
    }
    TRY(litryn_spelling_append(out, value + from, length - from));
    return litryn_spelling_append(out, "\"", 1);
}

/* Write a page producer's `numbering:` (field 0: a style's name, `none`, or a page format such as
 * `A-{n}`) or `start:` (field 1: a whole number from 1): `owner` is a designed page's id or a
 * paginate's. An empty value removes the option; an unchanged value, or removing one not written,
 * is no edit. */
litryn_result litryn_publishing_page_numbering(const litryn_publishing *p,
                                               const litryn_source *source, litryn_source_id id,
                                               litryn_u64 revision, const char *owner,
                                               unsigned field, const char *value, size_t length,
                                               char *bytes, size_t capacity,
                                               litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !owner || field > 1 ||
        (!value && length) || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_numbering *now = NULL;
    litryn_authored_origin record = {0};
    const size_t flow = find(&p->sequences, owner);
    if (flow != SIZE_MAX)
    {
        const litryn_publishing_sequence *t =
            (const litryn_publishing_sequence *)p->sequences.data + flow;
        now = &t->numbering;
        record = t->whole;
    }
    else
    {
        const litryn_publishing_page *pages = p->pages.data;
        for (size_t i = 0; i < p->pages.length && !now; ++i)
        {
            if (pages[i].sequence == SIZE_MAX && pages[i].opening != LITRYN_PUBLISHING_PAGE_BLANK &&
                !strcmp(pages[i].own_id, owner))
            {
                now = &pages[i].numbering;
                record = pages[i].own_origin;
            }
        }
    }
    /* A producer written without options, `\\paginate{…}`, takes its first in a new list. */
    if (!now || (!record.length && !record.start) || record.source_entry) /* Or in another file of
                                                                             the book. */
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!length)
    {
        const litryn_authored_origin binding = now->bindings[field];
        if (!binding.length)
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
        if (litryn_publishing_reads_value(p, field ? now->start_origin : now->origin))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
        litryn_authored_origin gone;
        TRY(litryn_publish_option_removal(source, revision, binding, &gone));
        litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
        TRY(litryn_publish_mutation_size(source, &edit, 1));
        *out = edit;
        return LITRYN_OK;
    }
    /* The value as source writes it, whole however long. */
    litryn_spelling spelling;
    litryn_spelling_init(&spelling, p->allocator);
    litryn_result r = LITRYN_OK;
    bool same = false;
    if (field == 1)
    {
        unsigned start = 0;
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned digit = (unsigned)(value[i] - '0');
            if (value[i] < '0' || value[i] > '9' || (!i && value[i] == '0') ||
                start > (LITRYN_PUBLISHING_START_MAX - digit) / 10)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            start = start * 10 + digit;
        }
        if (!start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        same = now->start == start;
        char digits[16];
        r = litryn_spelling_append(&spelling, digits,
                                   (size_t)snprintf(digits, sizeof(digits), "%u", start));
    }
    else
    {
        static const char *const styles[] = {"arabic",      "roman",   "upper-roman", "alpha",
                                             "upper-alpha", "symbols", "none"};
        unsigned style = 0;
        for (unsigned k = 0; k < 7 && !style; ++k)
        {
            style = strlen(styles[k]) == length && !memcmp(styles[k], value, length)
                        ? LITRYN_PUBLISHING_NUMBERING_ARABIC + k
                        : 0;
        }
        if (style)
        {
            same = !now->format && now->style == style;
            r = litryn_spelling_add(&spelling, styles[style - 1]);
        }
        else
        {
            /* A page format: its text, then one `{n}` or `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`,
             * `{n:*}`, compared by its text with each brace written once. */
            size_t prefix = 0;
            size_t fault = 0;
            size_t fault_length = 0;
            style = litryn_counter_page_format(value, length, NULL, &prefix, &fault, &fault_length);
            if (style == LITRYN_COUNTER_UNSET)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            bool text_same = now->format && now->style == style && now->prefix_length == prefix;
            for (size_t k = 0, i = 0; text_same && i < prefix; ++i)
            {
                text_same = now->prefix[i] == value[k];
                k += value[k] == '{' || value[k] == '}' ? 2 : 1;
            }
            same = text_same;
            r = litryn_publish_quoted_spelling(&spelling, value, length);
        }
    }
    const litryn_authored_origin origin = field ? now->start_origin : now->origin;
    if (r == LITRYN_OK && same)
    {
        *out = (litryn_source_edit){0};
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_reads_value(p, origin)
                ? LITRYN_ERROR_RELATIONSHIP
                : litryn_publish_field_edit(source, revision, record, origin,
                                            field ? "start" : "numbering", spelling.bytes, bytes,
                                            capacity, out);
    }
    litryn_spelling_destroy(&spelling);
    return r;
}

/* Whether `value` is a style's or kind's name as the editor writes one: an ASCII letter, then
 * letters, digits and hyphens. */
static bool style_name(const char *value, size_t length)
{
    if (!length)
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        const char c = value[i];
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter && (!i || !((c >= '0' && c <= '9') || c == '-')))
        {
            return false;
        }
    }
    return true;
}

/* When removing `gone` leaves an unnamed `for:` style holding its selector alone, as the editor
 * declares one for a single option, the removal takes the whole declaration and its line break. */
static litryn_result bare_selector_removal(const litryn_source *source, litryn_u64 revision,
                                           const litryn_publishing_style *style,
                                           litryn_authored_origin *gone)
{
    const litryn_authored_origin whole = style->whole; /* Its options, `(…)`. */
    char text[160];
    if (style->id[0] != '#' || style->library || whole.length >= sizeof(text) ||
        gone->start < whole.start || gone->start + gone->length > whole.start + whole.length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_source_copy(source, revision, whole.start, whole.length, text));
    /* The options without this one: `(`, one `for:` entry, then `)`. */
    const size_t cut = gone->start - whole.start;
    memmove(text + cut, text + cut + gone->length, whole.length - cut - gone->length);
    const size_t length = whole.length - gone->length;
    if (length < 2 || text[0] != '(' || text[length - 1] != ')')
    {
        return LITRYN_OK;
    }
    size_t at = 1;
    while (at < length && litryn_publish_source_space(text[at]))
    {
        ++at;
    }
    if (length - at < 4 || memcmp(text + at, "for", 3))
    {
        return LITRYN_OK;
    }
    unsigned depth = 0;
    for (size_t i = at; i + 1 < length; ++i)
    {
        const char c = text[i];
        if (c == '"' || c == '-' || (c == ',' && !depth))
        {
            return LITRYN_OK; /* A string, a comment or another entry: keep the declaration. */
        }
        depth += c == '(' || c == '[';
        depth -= (c == ')' || c == ']') && depth;
    }
    *gone = style->declaration;
    char after = 0;
    if (litryn_source_copy(source, revision, gone->start + gone->length, 1, &after) == LITRYN_OK &&
        after == '\n')
    {
        ++gone->length;
    }
    return LITRYN_OK;
}

/* The `for:` style other than `skip` that gives counter option `field` (numbering, reset-at,
 * mark-style, label-style) to the elements a selector picks, `command` at `level` (a figure's
 * `kind`, "" for the default one), *out NULL when none does: the numbering and the reset as the
 * semantic index finds them, the exact selector's before the general one (a heading's of any
 * level, a figure's of any kind), and a style's name as typography does. */
static litryn_result counter_supplier(const litryn_publishing *p, const char *command,
                                      unsigned level, const char *kind,
                                      const litryn_publishing_style *skip, unsigned field,
                                      const litryn_publishing_style **out)
{
    const litryn_publishing_style *styles = p->styles.data;
    const bool list = !strcmp(command, "list");
    const bool figure = !strcmp(command, "figure");
    *out = NULL;
    if (field >= 2)
    {
        /* As many as match, read in order. */
        const char *selected = list ? "numbered" : kind;
        size_t count = 0;
        TRY(litryn_publishing_for_styles(p, command, level, selected, NULL, 0, &count));
        if (!count)
        {
            return LITRYN_OK;
        }
        size_t *matched = NULL;
        TRY(litryn_allocate(p->allocator, count * sizeof(size_t), _Alignof(size_t),
                            (void **)&matched));
        size_t read = 0;
        litryn_result r =
            litryn_publishing_for_styles(p, command, level, selected, matched, count, &read);
        for (size_t m = 0; r == LITRYN_OK && !*out && m < read && m < count; ++m)
        {
            const litryn_publishing_style *t = styles + matched[m];
            const char *named = field == 2   ? t->mark_style
                                : field == 4 ? t->label_separator
                                             : t->label_style;
            /* A separator may be empty; a style's name never is. */
            *out = t != skip && strcmp(t->for_command, "item") && named && (field == 4 || named[0])
                       ? t
                       : NULL;
        }
        litryn_deallocate(p->allocator, matched, count * sizeof(size_t), _Alignof(size_t));
        return r;
    }
    for (int exact = 1; exact >= 0; --exact)
    {
        for (size_t i = 0; i < p->styles.length; ++i)
        {
            const litryn_publishing_style *t = styles + i;
            const bool selected =
                figure ? (exact ? kind[0] && !strcmp(t->for_kind, kind) : !t->for_kind[0])
                       : (exact ? t->for_level == level : !t->for_level);
            const bool sets = field == 0 ? t->numbering.style != 0 : t->numbering.reset != 0;
            if (t != skip && sets && selected && !strcmp(t->for_command, command) &&
                (!list || !strcmp(t->for_kind, "numbered")))
            {
                *out = t;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

/* A `for:` style's counter option removed (litryn_publishing_counter_style): `written`, its
 * value in `chosen`, with its binding; none to remove is no edit. */
static litryn_result counter_removal(const litryn_source *source, litryn_u64 revision,
                                     const litryn_publishing_style *chosen, unsigned field,
                                     litryn_authored_origin written, litryn_source_edit *out)
{
    if (!written.length)
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    litryn_authored_origin gone;
    TRY(litryn_publish_option_removal(source, revision, chosen->counter_bindings[field], &gone));
    TRY(bare_selector_removal(source, revision, chosen, &gone));
    litryn_source_edit edit = {.start = gone.start, .delete_length = gone.length};
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    *out = edit;
    return LITRYN_OK;
}

static const char *const counted_commands[] = {"",         "heading", "figure",   "list",   "table",
                                               "footnote", "endnote", "equation", "caption"};

const char *litryn_publishing_counted_command(unsigned command)
{
    return command >= 1 && command < sizeof counted_commands / sizeof *counted_commands
               ? counted_commands[command]
               : NULL;
}

const litryn_publishing_style *litryn_publishing_counter_style_chosen(const litryn_publishing *p,
                                                                      unsigned command,
                                                                      unsigned level,
                                                                      const char *kind)
{
    const char *const name = litryn_publishing_counted_command(command);
    /* `figure` is the default kind: as `for: \figure` alone. */
    const char *const selected = kind && *kind && strcmp(kind, "figure") ? kind : "";
    const litryn_publishing_style *styles = p && name ? p->styles.data : NULL;
    for (size_t i = 0; styles && i < p->styles.length; ++i)
    {
        const litryn_publishing_style *t = styles + i;
        if (!strcmp(t->for_command, name) && t->for_level == level &&
            !strcmp(t->for_kind, command == 3 ? "numbered" : selected))
        {
            return t;
        }
    }
    return NULL;
}

/* A counter option of the elements a `for:` style selects, in the first such style or a new one
 * (publishing.h). */
litryn_result litryn_publishing_counter_style(const litryn_publishing *p,
                                              const litryn_source *source, litryn_source_id id,
                                              litryn_u64 revision, unsigned command, unsigned level,
                                              const char *kind, unsigned field, const char *value,
                                              size_t length, char *bytes, size_t capacity,
                                              litryn_source_edit *out)
{
    const size_t kind_length = kind ? strlen(kind) : 0;
    if (!litryn_publish_mutation_source(p, source, id, revision) || command < 1 || command > 8 ||
        level > 6 || (command == 1 && !level) || (command != 1 && command != 3 && level) ||
        field >= LITRYN_PUBLISHING_COUNTER_FIELDS || (field == 2 && command != 5 && command != 6) ||
        (field == 4) != (command == 8) || (kind_length && command != 2) ||
        (kind_length && !style_name(kind, kind_length)) || (!value && length) || !bytes || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* `figure` is the default kind: as `for: \figure` alone. */
    const char *const selected = kind_length && strcmp(kind, "figure") ? kind : "";
    const litryn_publishing_style *chosen =
        litryn_publishing_counter_style_chosen(p, command, level, kind);
    if (chosen && (chosen->library || chosen->whole.source_entry))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library's or another file's: edited there. */
    }
    /* The host names `field` from this list (tools/editor_protocol.py). */
    static const char *const counter_fields[] = {"numbering", "reset-at", "mark-style",
                                                 "label-style", "label-separator"};
    _Static_assert(sizeof(counter_fields) / sizeof(*counter_fields) ==
                       LITRYN_PUBLISHING_COUNTER_FIELDS,
                   "a counter field each");
    const litryn_authored_origin written = !chosen      ? (litryn_authored_origin){0}
                                           : field == 0 ? chosen->numbering_origin
                                           : field == 1 ? chosen->reset_at_origin
                                           : field == 2 ? chosen->mark_style_origin
                                           : field == 3 ? chosen->label_style_origin
                                                        : chosen->label_separator_origin;
    if (written.length && litryn_publishing_reads_value(p, written))
    {
        return LITRYN_ERROR_RELATIONSHIP;
    }
    if (!length)
    {
        /* Removed: the elements take the style chain's or the default (nothing is declared). */
        return counter_removal(source, revision, chosen, field, written, out);
    }
    /* What the elements take without this style's option: another `for:` style's, else the
     * kind's own (LANGUAGE §8). A value equal to it is not written, and this style's goes. */
    const litryn_publishing_style *supplier = NULL;
    TRY(counter_supplier(p, counted_commands[command], level, selected, chosen, field, &supplier));
    bool given = false;
    /* The value as source writes it, whole however long: a style's name as it is, a numbering
     * or a reset as spelled here. */
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, p->allocator);
    litryn_result r = LITRYN_OK;
    bool same = false;
    if (field == 0)
    {
        litryn_semantic_numbering wanted;
        const bool named = litryn_semantic_numbering_read(value, length, false, &wanted);
        if (!named && !litryn_semantic_numbering_read(value, length, true, &wanted))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        same = written.length && chosen->numbering.style == wanted.style &&
               chosen->numbering.length == wanted.length &&
               (!wanted.length || !memcmp(chosen->numbering.format, wanted.format, wanted.length));
        /* Unset, headings and equations are unnumbered and the rest arabic with their kind's
         * label. */
        const litryn_semantic_numbering kind_default = {
            .style = command == 1 || command == 7 ? LITRYN_COUNTER_NONE : LITRYN_COUNTER_ARABIC};
        const litryn_semantic_numbering *inherited =
            supplier ? &supplier->numbering : &kind_default;
        given = inherited->style == wanted.style && inherited->length == wanted.length &&
                (!wanted.length || !memcmp(inherited->format, wanted.format, wanted.length));
        r = named ? litryn_spelling_append(&spelled, value, length)
                  : litryn_publish_quoted_spelling(&spelled, value, length);
    }
    else if (field == 1)
    {
        /* `none`, or the heading level a counter restarts at. */
        const bool none = length == 4 && !memcmp(value, "none", 4);
        if (!none && (length != 1 || value[0] < '1' || value[0] > '6'))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const unsigned reset = none ? LITRYN_SEMANTIC_RESET_NONE : (unsigned)(value[0] - '0');
        same = written.length && chosen->numbering.reset == reset;
        given = supplier && supplier->numbering.reset == reset;
        char heading[24];
        snprintf(heading, sizeof(heading), "\\heading(level: %c)", value[0]);
        r = litryn_spelling_add(&spelled, none ? "none" : heading);
    }
    else if (field == 4)
    {
        /* A caption's separator, valid UTF-8 litryn_counter_separator_valid admits. */
        if (!litryn_counter_separator_valid(value, length) ||
            !litryn_presentation_valid_text((const unsigned char *)value, length, false, NULL))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const char *was = chosen ? chosen->label_separator : NULL;
        same = written.length && was && !strncmp(was, value, length) && !was[length];
        /* Unset, a caption's label is followed by ". ". */
        const char *inherited = supplier ? supplier->label_separator : ". ";
        given = !strncmp(inherited, value, length) && !inherited[length];
        r = litryn_publish_quoted_spelling(&spelled, value, length);
    }
    else
    {
        /* A declared style's name. */
        const litryn_publishing_style *styles = p->styles.data;
        bool declared = false;
        for (size_t i = 0; i < p->styles.length && !declared; ++i)
        {
            declared = strlen(styles[i].id) == length && !memcmp(styles[i].id, value, length);
        }
        if (!style_name(value, length) || !declared)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const char *was = !chosen ? "" : field == 2 ? chosen->mark_style : chosen->label_style;
        same = written.length && !strncmp(was, value, length) && !was[length];
        const char *inherited = !supplier    ? ""
                                : field == 2 ? supplier->mark_style
                                             : supplier->label_style;
        given = supplier && !strncmp(inherited, value, length) && !inherited[length];
        r = litryn_spelling_append(&spelled, value, length);
    }
    if (r == LITRYN_OK && (same || given))
    {
        litryn_spelling_destroy(&spelled);
        if (same)
        {
            *out = (litryn_source_edit){0};
            return LITRYN_OK;
        }
        return counter_removal(source, revision, chosen, field, written, out);
    }
    if (r == LITRYN_OK && chosen)
    {
        r = litryn_publish_field_edit(source, revision, chosen->whole, written,
                                      counter_fields[field], spelled.bytes, bytes, capacity, out);
    }
    if (r != LITRYN_OK || chosen)
    {
        litryn_spelling_destroy(&spelled);
        return r;
    }
    litryn_spelling declaration;
    litryn_spelling_init(&declaration, p->allocator);
    char selector[64];
    if (command == 1)
    {
        snprintf(selector, sizeof(selector), "\\heading(level: %u)", level);
    }
    else if (command == 2 && selected[0])
    {
        snprintf(selector, sizeof(selector), "\\figure(kind: ");
    }
    else if (command == 3)
    {
        snprintf(selector, sizeof(selector),
                 level ? "\\list(kind: numbered, level: %u)" : "\\list(kind: numbered)", level);
    }
    else
    {
        snprintf(selector, sizeof(selector), "\\%s", counted_commands[command]);
    }
    const char *const parts[] = {"\\style(for: ",
                                 selector,
                                 command == 2 && selected[0] ? selected : "",
                                 command == 2 && selected[0] ? ")" : "",
                                 ", ",
                                 counter_fields[field],
                                 ": "};
    for (size_t k = 0; r == LITRYN_OK && k < sizeof(parts) / sizeof(*parts); ++k)
    {
        r = litryn_spelling_add(&declaration, parts[k]);
    }
    r = r == LITRYN_OK ? litryn_spelling_append(&declaration, spelled.bytes, spelled.length) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&declaration, ")") : r;
    r = r == LITRYN_OK ? litryn_publish_declaration_edit(p, source, revision, declaration.bytes,
                                                         declaration.length, bytes, capacity, out)
                       : r;
    litryn_spelling_destroy(&declaration);
    litryn_spelling_destroy(&spelled);
    return r;
}

/* A CMYK record as the shape inspector writes it (LANGUAGE §5): `(c: 80%, m: 10%, y: 0%, k:
 * 20%)`, each share a whole from 0 to 100 with at most two decimals, written as source writes a
 * number. */
static bool cmyk_record(const char *spelled)
{
    static const char *const keys[4] = {"(c: ", ", m: ", ", y: ", ", k: "};
    const char *at = spelled;
    for (size_t i = 0; i < 4; ++i)
    {
        const size_t key = strlen(keys[i]);
        if (strncmp(at, keys[i], key))
        {
            return false;
        }
        at += key;
        const char *const number = at;
        unsigned whole = 0;
        unsigned fraction = 0;
        unsigned decimals = 0;
        while (*at >= '0' && *at <= '9' && at - number < 4)
        {
            whole = whole * 10 + (unsigned)(*at++ - '0');
        }
        const bool digits = at > number;
        const bool leading = at - number > 1 && *number == '0';
        if (*at == '.')
        {
            while (*++at >= '0' && *at <= '9' && decimals < 3)
            {
                fraction = fraction * 10 + (unsigned)(*at - '0');
                ++decimals;
            }
            /* As source writes a number: a digit after the point, no trailing zero. */
            if (!decimals || decimals > 2 || !(fraction % 10))
            {
                return false;
            }
        }
        if (!digits || leading || whole > 100 || (whole == 100 && fraction) || *at++ != '%')
        {
            return false;
        }
    }
    return !strcmp(at, ")");
}

litryn_result litryn_publishing_graphic_paint(const litryn_publishing *p,
                                              const litryn_source *source, litryn_source_id id,
                                              litryn_u64 revision, const char *graphic,
                                              const char *color, char *bytes, size_t capacity,
                                              litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !graphic || !color || !bytes ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = strlen(color);
    const bool none = !strcmp(color, "none");
    const size_t named = find(&p->values, color);
    const litryn_publishing_value *values = p->values.data;
    const bool gradient =
        named != SIZE_MAX && values[named].kind == LITRYN_PUBLISHING_VALUE_GRADIENT;
    const bool known = named != SIZE_MAX
                           ? values[named].kind == LITRYN_PUBLISHING_VALUE_COLOR || gradient
                           : none || litryn_color_release(color, NULL, NULL) || cmyk_record(color);
    const size_t at = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, graphic);
    if (!known || at == SIZE_MAX || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_graphic *g = (const litryn_publishing_graphic *)p->graphics.data + at;
    if (g->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    const bool line = g->kind == LITRYN_PUBLISHING_LINE;
    if (g->node == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A derived row is its source shape's to change. */
    }
    if (line && none)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A line has no fill, and is its stroke. */
    }
    if (line && parts_of(p, g).line->named)
    {
        return LITRYN_ERROR_RELATIONSHIP; /* A line's name is the whole line: edit its \\let. */
    }
    /* Its fill, or a line's stroke: the paint written, or a new one where none is. */
    litryn_source_edit edit = {.start = g->color_value.start,
                               .delete_length = g->color_value.length};
    const char *name = "";
    litryn_publish_option_place place = {.before = "", .after = ""};
    const bool covers = (g->styled_options & LITRYN_PUBLISHING_COVERED_FILL) != 0;
    if (none && !covers && !(g->styled_options & LITRYN_PUBLISHING_STYLED_FILL))
    {
        /* No style gives it a fill: its own, if it has one, goes. */
        litryn_publishing_graphic_plan plan = {0};
        char scratch[1];
        TRY(litryn_publish_box_option(source, revision, g->whole, "fill", g->color_value, color,
                                      true, false, scratch, sizeof(scratch), &plan));
        TRY(litryn_publish_mutation_size(source, plan.edits, plan.count));
        *out = plan.count ? plan.edits[0] : (litryn_source_edit){0};
        return LITRYN_OK;
    }
    if (none && !covers && !(g->paints & LITRYN_PUBLISHING_FILLED))
    {
        *out = (litryn_source_edit){0}; /* Its style's fill is none. */
        return LITRYN_OK;
    }
    if (!g->color_value.length)
    {
        /* First in a line's stroke record, or first of the shape's own options. */
        const bool record = line && g->stroke_value.length;
        place = litryn_publish_first_option(record ? g->stroke_value : g->whole, false);
        edit.start = place.start;
        name = record ? "paint: " : line ? "stroke: " : "fill: ";
    }
    bool same = false;
    TRY(litryn_publish_source_is(source, revision, g->color_value, color, length, &same));
    if (same)
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, g->color_value.start, g->color_value.length,
                            litryn_publish_scan_comment, &scan));
    const size_t b = strlen(place.before);
    const size_t a = b + strlen(name);
    const size_t z = strlen(place.after);
    if (scan.found || length > capacity || a + z > capacity - length)
    {
        return scan.found ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_LIMIT;
    }
    edit.insert = bytes;
    edit.insert_length = a + length + z;
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    memcpy(bytes, place.before, b);
    memcpy(bytes + b, name, a - b);
    memcpy(bytes + a, color, length);
    memcpy(bytes + a + length, place.after, z);
    *out = edit;
    return LITRYN_OK;
}

/* Whether bytes hold anything but list separators: commas and white space. */
typedef struct separator_scan
{
    bool other;
} separator_scan;

static litryn_result scan_separator(void *user, const unsigned char *bytes, size_t count)
{
    separator_scan *s = user;
    for (size_t i = 0; i < count; ++i)
    {
        s->other |= bytes[i] != ',' && bytes[i] != ' ' && bytes[i] != '\n' && bytes[i] != '\t' &&
                    bytes[i] != '\r';
    }
    return LITRYN_OK;
}

litryn_publish_option_place litryn_publish_first_option(litryn_authored_origin list, bool compact)
{
    if (!list.length)
    {
        return (litryn_publish_option_place){.start = list.start, .before = "(", .after = ")"};
    }
    return (litryn_publish_option_place){.start = list.start + 1,
                                         .before = "",
                                         .after = list.length == 2 ? ""
                                                  : compact        ? ","
                                                                   : ", "};
}

litryn_result litryn_publishing_graphic_wrap(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision, const char *graphic,
                                             unsigned field, const char *value, char *bytes,
                                             size_t capacity, litryn_source_edit out[3],
                                             size_t *count)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !graphic || !value || !bytes ||
        !out || !count || field > 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    const size_t at = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, graphic);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_graphic *g = (const litryn_publishing_graphic *)p->graphics.data + at;
    if (g->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    const litryn_publishing_node *nodes = p->nodes.data;
    const litryn_publishing_owner *owners = p->owners.data;
    if (g->node == SIZE_MAX || g->node >= p->nodes.length ||
        owners[nodes[g->node].owner].kind != LITRYN_PUBLISHING_OWNER_PAGE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* What W1 and W2 wrap: a leaf on a page. */
    }
    const litryn_publishing_wrap *w = litryn_publish_shape_wrap_of(p, g);
    char spelled[48];
    int n = 0;
    litryn_authored_origin changed[3];
    size_t changes = 0;
    bool styled_none = false;
    /* A new `wrap:`, or a gap or side given where none is written (its object style's wrap):
     * first in the list. */
    const litryn_publish_option_place place = litryn_publish_first_option(g->whole, false);
    if (field == 0)
    {
        static const char *const kinds[] = {"none", "bounds", "jump", "jump-column", "outline"};
        size_t k = 0;
        while (k < 5 && strcmp(value, kinds[k]))
        {
            ++k;
        }
        /* A line has no outline to follow, and W3 follows none under a clip or a mask. */
        bool outlined = k == LITRYN_PUBLISHING_WRAP_OUTLINE && g->kind != LITRYN_PUBLISHING_LINE;
        for (size_t up = nodes[g->node].parent; outlined && up < p->nodes.length;
             up = nodes[up].parent)
        {
            const litryn_publishing_effect *e = litryn_publish_effect_of(p, &nodes[up]);
            outlined = e->clip == SIZE_MAX && !e->clip_id[0] && e->mask == SIZE_MAX &&
                       !e->mask_inline && !e->mask_id[0];
        }
        if (k == 5 || (k == LITRYN_PUBLISHING_WRAP_OUTLINE && !outlined))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (k == w->kind && (k || !w->binding.length))
        {
            return LITRYN_OK;
        }
        if (!k)
        {
            /* None: the wrap goes, with its gap and side; a wrap its object style gives (none
             * written in the call) is turned off by the object's own `wrap: none`. */
            styled_none = !w->value.length;
            const litryn_authored_origin bindings[3] = {w->binding, w->gap_binding,
                                                        w->side_binding};
            for (size_t b = 0; b < 3; ++b)
            {
                if (bindings[b].length)
                {
                    changed[changes++] = bindings[b];
                }
            }
            if (styled_none && !changes)
            {
                n = snprintf(spelled, sizeof(spelled), "%swrap: none%s", place.before, place.after);
            }
        }
        else if (w->value.length)
        {
            changed[changes++] = w->value;
            n = snprintf(spelled, sizeof(spelled), "%s", value);
        }
        else
        {
            n = snprintf(spelled, sizeof(spelled), "%swrap: %s%s", place.before, value,
                         place.after);
        }
    }
    else if (field == 2)
    {
        /* Its side: `largest`, the default, removes it. */
        static const char *const sides[] = {"largest", "left",    "right",
                                            "inside",  "outside", "both"};
        size_t k = 0;
        while (k < 6 && strcmp(value, sides[k]))
        {
            ++k;
        }
        if (k == 6 || !w->kind)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (k == w->side && (k || !w->side_binding.length))
        {
            return LITRYN_OK;
        }
        if (!k && w->side_binding.length)
        {
            changed[changes++] = w->side_binding;
        }
        else if (w->side_value.length)
        {
            changed[changes++] = w->side_value;
            n = snprintf(spelled, sizeof(spelled), "%s", value);
        }
        else if (!w->value.length)
        {
            /* A styled side or wrap: the object's own side, `largest` included. */
            n = snprintf(spelled, sizeof(spelled), "%swrap-side: %s%s", place.before, value,
                         place.after);
        }
        else
        {
            /* After `wrap:`, whose value is written. */
            changed[changes++] =
                (litryn_authored_origin){.start = w->value.start + w->value.length, .length = 0};
            n = snprintf(spelled, sizeof(spelled), ", wrap-side: %s", value);
        }
    }
    else
    {
        /* A gap in points: digits with at most two decimals; 0 removes it. */
        const size_t length = strlen(value);
        bool digits = length && length < 12;
        size_t point = 0;
        for (size_t i = 0; digits && i < length; ++i)
        {
            point += value[i] == '.';
            digits =
                (value[i] >= '0' && value[i] <= '9') || (value[i] == '.' && i && i + 1 < length);
        }
        if (!digits || point > 1 || !w->kind)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool zero = strspn(value, "0.") == length;
        const bool gap = w->gap.set != 0; /* Its own or its object style's. */
        if (zero && !w->gap_binding.length && !gap)
        {
            return LITRYN_OK;
        }
        if (zero && w->gap_binding.length)
        {
            changed[changes++] = w->gap_binding;
        }
        else if (w->gap_value.length)
        {
            changed[changes++] = w->gap_value;
            n = snprintf(spelled, sizeof(spelled), "%spt", value);
        }
        else if (!w->value.length)
        {
            /* A styled gap or wrap: the object's own gap, 0 included. */
            n = snprintf(spelled, sizeof(spelled), "%swrap-gap: %spt%s", place.before, value,
                         place.after);
        }
        else if (zero)
        {
            /* A styled gap beside a written wrap: the object's own 0 after it. */
            changed[changes++] =
                (litryn_authored_origin){.start = w->value.start + w->value.length, .length = 0};
            n = snprintf(spelled, sizeof(spelled), ", wrap-gap: 0pt");
        }
        else
        {
            /* After `wrap:`, whose value is written. */
            changed[changes++] =
                (litryn_authored_origin){.start = w->value.start + w->value.length, .length = 0};
            n = snprintf(spelled, sizeof(spelled), ", wrap-gap: %spt", value);
        }
    }
    for (size_t k = 0; k < changes; ++k)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, changed[k].start, changed[k].length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (n < 0 || (size_t)n > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!changes)
    {
        out[0] =
            (litryn_source_edit){.start = place.start, .insert = bytes, .insert_length = (size_t)n};
        memcpy(bytes, spelled, (size_t)n);
        *count = 1;
        return LITRYN_OK;
    }
    if (n)
    {
        /* One replacement, or one insertion after the wrap's value. */
        memcpy(bytes, spelled, (size_t)n);
        out[0] = (litryn_source_edit){.start = changed[0].start,
                                      .delete_length = changed[0].length,
                                      .insert = bytes,
                                      .insert_length = (size_t)n};
        *count = 1;
        return LITRYN_OK;
    }
    /* Removals, in source order. */
    for (size_t i = 1; i < changes; ++i)
    {
        for (size_t k = i; k && changed[k].start < changed[k - 1].start; --k)
        {
            const litryn_authored_origin held = changed[k];
            changed[k] = changed[k - 1];
            changed[k - 1] = held;
        }
    }
    /* Bindings with only separators between them go as one: no two removals share a comma. */
    size_t kept = 0;
    for (size_t k = 0; k < changes; ++k)
    {
        if (kept)
        {
            litryn_authored_origin *last = &changed[kept - 1];
            const size_t end = last->start + last->length;
            separator_scan between = {0};
            TRY(litryn_source_visit(source, revision, end, changed[k].start - end, scan_separator,
                                    &between));
            if (!between.other)
            {
                last->length = changed[k].start + changed[k].length - last->start;
                continue;
            }
        }
        changed[kept++] = changed[k];
    }
    for (size_t k = 0; k < kept; ++k)
    {
        litryn_authored_origin gone = changed[k];
        if (k || !styled_none)
        {
            TRY(litryn_publish_binding_removal(source, revision, changed[k], &gone));
        }
        out[k] = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
        if (!k && styled_none)
        {
            /* The first own gap or side becomes the object's `wrap: none`. */
            memcpy(bytes, "wrap: none", 10);
            out[k].insert = bytes;
            out[k].insert_length = 10;
        }
        if (k && out[k].start < out[k - 1].start + out[k - 1].delete_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *count = kept;
    return LITRYN_OK;
}

/* A frame leaving its path: its path options' bindings, in source order, removed after the
 * `count` edits already in out[] (each removal with its comma, bindings with only separators
 * between them as one), and every edit put in source order; overlapping edits refuse. */
static litryn_result path_options_gone(const litryn_source *source, litryn_u64 revision,
                                       litryn_authored_origin options[5], size_t option_count,
                                       litryn_source_edit out[7], size_t *count)
{
    size_t kept = 0;
    for (size_t k = 0; k < option_count; ++k)
    {
        if (kept)
        {
            litryn_authored_origin *last = &options[kept - 1];
            const size_t end = last->start + last->length;
            separator_scan between = {0};
            TRY(litryn_source_visit(source, revision, end, options[k].start - end, scan_separator,
                                    &between));
            if (!between.other)
            {
                last->length = options[k].start + options[k].length - last->start;
                continue;
            }
        }
        options[kept++] = options[k];
    }
    for (size_t k = 0; k < kept; ++k)
    {
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, options[k], &gone));
        size_t at = (*count)++;
        for (; at && out[at - 1].start > gone.start; --at)
        {
            out[at] = out[at - 1];
        }
        out[at] = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
    }
    for (size_t k = 1; k < *count; ++k)
    {
        if (out[k].start < out[k - 1].start + out[k - 1].delete_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_frame_shape(const litryn_publishing *p, const litryn_source *source,
                                            litryn_source_id id, litryn_u64 revision,
                                            const char *frame, const char *value, char *bytes,
                                            size_t capacity, litryn_source_edit out[7],
                                            size_t *count)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !frame || !value || !bytes ||
        !out || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    const size_t at = find(&p->frames, frame);
    if (at == SIZE_MAX || at >= p->source_frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = (const litryn_publishing_frame *)p->frames.data + at;
    if (f->own_origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    const litryn_publishing_node *nodes = p->nodes.data;
    /* In a page's tree, directly or in its groups. */
    if (f->area || f->generated || f->instance || f->node >= p->nodes.length ||
        nodes[f->node].owner >= p->owners.length ||
        ((const litryn_publishing_owner *)p->owners.data)[nodes[f->node].owner].kind !=
            LITRYN_PUBLISHING_OWNER_PAGE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool rectangle = !strcmp(value, "rectangle");
    const bool ellipse = !strcmp(value, "ellipse");
    /* Text on a path: `along:` and a declared outline's name. */
    const bool along = !strncmp(value, "along:", 6);
    const char *named = along ? value + 6 : value;
    const litryn_publishing_shape *shapes = p->shapes.data;
    if ((along || (!rectangle && !ellipse)) && litryn_publish_shape_named(p, named) == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Already that: a rectangle, a declared outline by that name, or an ellipse call. */
    if ((rectangle && !f->shaped) ||
        (f->shaped && f->along == along && !rectangle && !ellipse && f->shape_id[0] &&
         !strcmp(f->shape_id, named)) ||
        (f->shaped && !f->along && ellipse && !f->shape_id[0] &&
         shapes[f->shape].kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE))
    {
        return LITRYN_OK;
    }
    /* Leaving its path: every path option written on it goes in the same edit. */
    litryn_authored_origin options[5];
    size_t option_count = 0;
    for (size_t k = 0; f->along && !along && k < 5; ++k)
    {
        if (f->path_bindings[k].length)
        {
            comment_scan scan = {0};
            TRY(litryn_source_visit(source, revision, f->path_bindings[k].start,
                                    f->path_bindings[k].length, litryn_publish_scan_comment,
                                    &scan));
            if (scan.found)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t slot = option_count++;
            for (; slot && options[slot - 1].start > f->path_bindings[k].start; --slot)
            {
                options[slot] = options[slot - 1];
            }
            options[slot] = f->path_bindings[k];
        }
    }
    if (!f->shaped && (!f->size_bindings[0].length || !f->size_bindings[1].length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its size as written where it is: the box's width and height, or a rectangle's or ellipse's
     * call's; otherwise the box's exact size. */
    litryn_authored_origin sizes[2] = {{0}, {0}};
    if (!f->shaped)
    {
        sizes[0] = f->origins[LITRYN_PUBLISHING_WIDTH];
        sizes[1] = f->origins[LITRYN_PUBLISHING_HEIGHT];
    }
    else if (!f->shape_id[0] && (shapes[f->shape].kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE ||
                                 shapes[f->shape].kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE))
    {
        sizes[0] = shapes[f->shape].origins[2];
        sizes[1] = shapes[f->shape].origins[3];
    }
    char spelled[2][64];
    for (size_t k = 0; k < 2; ++k)
    {
        size_t length = 0;
        if (sizes[k].length && sizes[k].length < sizeof(spelled[k]))
        {
            TRY(litryn_source_copy(source, revision, sizes[k].start, sizes[k].length, spelled[k]));
            length = sizes[k].length;
        }
        else
        {
            TRY(extend_length(spelled[k], sizeof(spelled[k]), &length, "",
                              f->lengths[LITRYN_PUBLISHING_WIDTH + k]));
            /* A curve's extreme is rarely a round length: one with no plain spelling is written
             * rounded up to a hundredth of a millimetre, so the box still holds the outline. */
            const litryn_quantity_rational size = f->lengths[LITRYN_PUBLISHING_WIDTH + k].absolute;
            if (memchr(spelled[k], '/', length) && size.numerator <= UINT64_MAX / 12700 &&
                size.denominator <= UINT64_MAX / 5)
            {
                const litryn_u64 over = size.numerator * 12700;
                const litryn_u64 under = size.denominator * 5;
                const litryn_u64 hundredths = over / under + (over % under != 0);
                const unsigned long long whole = hundredths / 100;
                const unsigned long long part = hundredths % 100;
                const int n =
                    !part ? snprintf(spelled[k], sizeof(spelled[k]), "%llumm", whole)
                    : part % 10
                        ? snprintf(spelled[k], sizeof(spelled[k]), "%llu.%02llumm", whole, part)
                        : snprintf(spelled[k], sizeof(spelled[k]), "%llu.%llumm", whole, part / 10);
                if (n < 0 || (size_t)n >= sizeof(spelled[k]))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                length = (size_t)n;
            }
        }
        spelled[k][length] = 0;
    }
    char text[256];
    size_t used = 0;
    if (rectangle || ellipse)
    {
        const int n = snprintf(text, sizeof(text),
                               rectangle ? "width: %s, height: %s"
                                         : "shape: \\ellipse(width: %s, height: %s)",
                               spelled[0], spelled[1]);
        if (n < 0 || (size_t)n >= sizeof(text))
        {
            return LITRYN_ERROR_LIMIT;
        }
        used = (size_t)n;
    }
    else
    {
        const int n = snprintf(text, sizeof(text), along ? "along: %s" : "shape: %s", named);
        if (n < 0 || (size_t)n >= sizeof(text))
        {
            return LITRYN_ERROR_LIMIT;
        }
        used = (size_t)n;
    }
    if (used > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(bytes, text, used);
    /* What gives way: the shape's binding, or width's and height's. */
    litryn_authored_origin first = f->shaped ? f->shape_binding : f->size_bindings[0];
    litryn_authored_origin second = f->shaped ? (litryn_authored_origin){0} : f->size_bindings[1];
    if (second.length && second.start < first.start)
    {
        const litryn_authored_origin held = first;
        first = second;
        second = held;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const litryn_authored_origin *o = k ? &second : &first;
        if (!o->length)
        {
            continue;
        }
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, o->start, o->length, litryn_publish_scan_comment,
                                &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (second.length)
    {
        const size_t end = first.start + first.length;
        separator_scan between = {0};
        TRY(litryn_source_visit(source, revision, end, second.start - end, scan_separator,
                                &between));
        if (!between.other)
        {
            /* Only separators between them: one replacement over both. */
            first.length = second.start + second.length - first.start;
            second.length = 0;
        }
    }
    out[0] = (litryn_source_edit){.start = first.start,
                                  .delete_length = first.length,
                                  .insert = bytes,
                                  .insert_length = used};
    *count = 1;
    if (second.length)
    {
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, second, &gone));
        if (gone.start < first.start + first.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out[1] = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
        *count = 2;
    }
    return option_count ? path_options_gone(source, revision, options, option_count, out, count)
                        : LITRYN_OK;
}

litryn_result litryn_publishing_frame_path_option(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, const char *frame,
                                                  unsigned field, const char *value, char *bytes,
                                                  size_t capacity, litryn_source_edit *out,
                                                  size_t *count)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !frame || !value || !bytes ||
        !out || !count || field > 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    const size_t at = find(&p->frames, frame);
    if (at == SIZE_MAX || at >= p->source_frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_frame *f = (const litryn_publishing_frame *)p->frames.data + at;
    if (f->own_origin.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    /* Each field's words, its default first (litryn_publish_path_options). */
    static const char *const words[3][5] = {{"top", "bottom", NULL, NULL, NULL},
                                            {"baseline", "center", "ascender", "descender", NULL},
                                            {"rainbow", "skew", "ribbon", "stair", "gravity"}};
    static const char *const names[3] = {"path-side", "path-align", "path-effect"};
    size_t chosen = 5;
    for (size_t j = 0; j < 5 && chosen == 5; ++j)
    {
        chosen = words[field][j] && !strcmp(value, words[field][j]) ? j : chosen;
    }
    if (!f->along || f->generated || f->instance || chosen == 5)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t current = field == 0   ? (size_t)f->path_bottom
                           : field == 1 ? (size_t)f->path_align
                                        : (size_t)f->path_effect;
    const litryn_authored_origin was = f->path_bindings[field];
    if (chosen == current && (chosen || !was.length))
    {
        return LITRYN_OK;
    }
    char written[32];
    const int n = snprintf(written, sizeof(written), "%s: %s", names[field], value);
    if (n < 0 || (size_t)n + 2 > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (was.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, was.start, was.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!chosen)
        {
            /* The default: the option goes. */
            litryn_authored_origin gone;
            TRY(litryn_publish_binding_removal(source, revision, was, &gone));
            *out = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
            *count = 1;
            return LITRYN_OK;
        }
        memcpy(bytes, written, (size_t)n);
        *out = (litryn_source_edit){.start = was.start,
                                    .delete_length = was.length,
                                    .insert = bytes,
                                    .insert_length = (size_t)n};
        *count = 1;
        return LITRYN_OK;
    }
    /* After its `along:` binding. */
    bytes[0] = ',';
    bytes[1] = ' ';
    memcpy(bytes + 2, written, (size_t)n);
    *out = (litryn_source_edit){.start = f->shape_binding.start + f->shape_binding.length,
                                .insert = bytes,
                                .insert_length = (size_t)n + 2};
    *count = 1;
    return LITRYN_OK;
}

litryn_result litryn_publishing_graphic_overprint(const litryn_publishing *p,
                                                  const litryn_source *source, litryn_source_id id,
                                                  litryn_u64 revision, const char *graphic,
                                                  const char *value, char *bytes, size_t capacity,
                                                  litryn_source_edit *out)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !graphic || !value || !bytes ||
        !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, graphic);
    const bool none = !strcmp(value, "none");
    if (at == SIZE_MAX ||
        (!none && strcmp(value, "fill") && strcmp(value, "stroke") && strcmp(value, "both")))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_graphic *g = (const litryn_publishing_graphic *)p->graphics.data + at;
    if (g->whole.source_entry || g->node == SIZE_MAX || /* Another file's: edited there. */
        (g->kind == LITRYN_PUBLISHING_LINE && strcmp(value, "none") && strcmp(value, "stroke")))
    {
        /* A derived row is its source shape's to change; a line has a stroke only. */
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char asked =
        (unsigned char)(!strcmp(value, "fill")     ? LITRYN_PUBLISHING_FILLED
                        : !strcmp(value, "stroke") ? LITRYN_PUBLISHING_STROKED
                        : !strcmp(value, "both")
                            ? LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED
                            : 0u);
    if (asked == g->overprint && (asked || !g->overprint_binding.length))
    {
        *out = (litryn_source_edit){0};
        return LITRYN_OK;
    }
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, g->overprint_binding.start,
                            g->overprint_binding.length, litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_source_edit edit = {0};
    char spelled[40];
    int n = 0;
    if (none)
    {
        /* The default: the option goes. */
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, g->overprint_binding, &gone));
        edit = (litryn_source_edit){.start = gone.start, .delete_length = gone.length};
    }
    else if (g->overprint_value.length)
    {
        edit = (litryn_source_edit){.start = g->overprint_value.start,
                                    .delete_length = g->overprint_value.length};
        n = snprintf(spelled, sizeof(spelled), "%s", value);
    }
    else
    {
        const litryn_publish_option_place place = litryn_publish_first_option(g->whole, false);
        edit.start = place.start;
        n = snprintf(spelled, sizeof(spelled), "%soverprint: %s%s", place.before, value,
                     place.after);
    }
    if (n < 0 || (size_t)n > capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    edit.insert = n ? bytes : NULL;
    edit.insert_length = (size_t)n;
    TRY(litryn_publish_mutation_size(source, &edit, 1));
    memcpy(bytes, spelled, (size_t)n);
    *out = edit;
    return LITRYN_OK;
}

bool litryn_publish_points_word(const char *value, litryn_u64 *tenths)
{
    litryn_u64 whole = 0;
    litryn_u64 fraction = 0;
    size_t digits = 0;
    size_t decimals = 0;
    const char *at = value;
    for (; *at >= '0' && *at <= '9'; ++at)
    {
        whole = whole * 10 + (litryn_u64)(*at - '0');
        ++digits;
    }
    if (*at == '.')
    {
        for (++at; *at >= '0' && *at <= '9'; ++at)
        {
            fraction = fraction * 10 + (litryn_u64)(*at - '0');
            ++decimals;
        }
        if (!decimals)
        {
            return false;
        }
    }
    if (*at || !digits || digits > 4 || decimals > 4 || (digits > 1 && value[0] == '0'))
    {
        return false; /* As source writes a number: no leading zero but before the point. */
    }
    for (size_t k = decimals; k < 4; ++k)
    {
        fraction *= 10;
    }
    *tenths = whole * 10000 + fraction;
    return *tenths != 0;
}

/* The binding `option: value` a value belongs to: back over spaces, the colon and its name. */
litryn_result litryn_publish_option_binding(const litryn_source *source, litryn_u64 revision,
                                            const char *option, litryn_authored_origin value,
                                            litryn_authored_origin *out)
{
    const size_t length = strlen(option);
    size_t at = value.start;
    char byte = 0;
    while (at)
    {
        TRY(litryn_publish_source_byte(source, revision, at - 1, &byte));
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
        {
            break;
        }
        --at;
    }
    if (!at || byte != ':')
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    --at;
    while (at)
    {
        TRY(litryn_publish_source_byte(source, revision, at - 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        --at;
    }
    bool named = false;
    if (at < length ||
        litryn_publish_source_is(source, revision,
                                 (litryn_authored_origin){.start = at - length, .length = length},
                                 option, length, &named) != LITRYN_OK ||
        !named)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_origin){.start = at - length,
                                    .length = value.start + value.length - at + length};
    return LITRYN_OK;
}

/* One part of the stroke of a drawn shape, a frame's own paint or a style's or a paragraph's box
 * `g`, its line `lp` (litryn_publishing_graphic_line); the caller has found it written. A value
 * equal to the part's default takes the part away, except a width with `kept`, which is written as
 * any other (it then stands over what a style gives); an empty value takes the part away. */
litryn_result litryn_publish_line_part_edit(const litryn_publishing *p, const litryn_source *source,
                                            litryn_u64 revision, const litryn_publishing_graphic *g,
                                            const litryn_publishing_line_part *lp, unsigned part,
                                            const char *value, char *bytes, size_t capacity,
                                            litryn_publishing_graphic_plan *out, bool compact,
                                            bool kept)
{
    if (g->whole.source_entry)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: edited in its own
                                                 session. */
    }
    static const char *const words[LITRYN_LINE_PARTS][5] = {
        {0},
        {0},
        {"solid", "dashed", "dotted"},
        {"butt", "round", "square"},
        {"miter", "round", "bevel"},
        {"center", "inside", "outside"},
        {"none", "arrow", "triangle", "circle", "bar"},
        {"none", "arrow", "triangle", "circle", "bar"},
    };
    const bool line = g->kind == LITRYN_PUBLISHING_LINE;
    const bool outlined = g->kind == LITRYN_PUBLISHING_PATH || g->name.length;
    /* The parts its shape takes (as its lowering does) and a stroke to merge into. */
    if ((line && part == 5) || (!line && !outlined && part >= 6) ||
        !(g->paints & LITRYN_PUBLISHING_STROKED) || g->edges)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A stroke by edge is edited edge by edge. */
    }
    if (lp->named)
    {
        return LITRYN_ERROR_RELATIONSHIP; /* A line's name is the whole line: edit its \\let. */
    }
    /* The word: its spelling, and whether it is the default the part then returns to. */
    litryn_line_value next = lp->line;
    char spelled[64] = {0};
    bool fallback = false;
    if (!value[0])
    {
        fallback = true;
    }
    else if (part == 1)
    {
        litryn_u64 tenths = 0;
        if (!litryn_publish_points_word(value, &tenths))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        fallback = tenths == 10000 && !kept;
        snprintf(spelled, sizeof(spelled), "%spt", value);
    }
    else
    {
        unsigned char index = 0;
        while (index < 5 && words[part][index] && strcmp(words[part][index], value))
        {
            ++index;
        }
        if (index == 5 || !words[part][index])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        fallback = index == 0;
        snprintf(spelled, sizeof(spelled), "%s",
                 part != 2    ? value
                 : index == 1 ? (compact ? "[3pt,2pt]" : "[3pt, 2pt]")
                              : (compact ? "[1pt,1pt]" : "[1pt, 1pt]"));
        unsigned char *slot = part == 3   ? &next.cap
                              : part == 4 ? &next.join
                              : part == 5 ? &next.align
                              : part == 6 ? &next.start
                                          : &next.end;
        if (part != 2)
        {
            *slot = index;
        }
    }
    if (litryn_publish_stroke_ends_part(p, g, &next, outlined))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Its outline cannot draw that. */
    }
    litryn_publishing_graphic_plan plan = {0};
    char added[128];
    const litryn_authored_origin stroke = g->stroke_value;
    const litryn_authored_origin written = lp->parts[part];
    const litryn_authored_origin binding = lp->bindings[part];
    bool record = false;
    size_t parts = 0;
    size_t last = 0;
    for (size_t k = 0; k < LITRYN_LINE_PARTS; ++k)
    {
        record |= lp->bindings[k].length != 0;
        parts += k && lp->bindings[k].length;
        const size_t end = lp->bindings[k].start + lp->bindings[k].length;
        last = lp->bindings[k].length && end > last ? end : last;
    }
    const litryn_authored_origin paint = lp->parts[0];
    /* What changes lies within the written stroke: a comment anywhere in it refuses. */
    const litryn_authored_origin scope = stroke;
    if (scope.length)
    {
        comment_scan scan = {0};
        TRY(litryn_source_visit(source, revision, scope.start, scope.length,
                                litryn_publish_scan_comment, &scan));
        if (scan.found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Taking a part away leaves the value it reads as it is. */
        if (value[0] && written.length && litryn_publishing_reads_value(p, written))
        {
            return LITRYN_ERROR_RELATIONSHIP;
        }
    }
    if (written.length && !fallback)
    {
        /* Replaced in place, unless it is already that. */
        char now[64];
        if (written.length == strlen(spelled) &&
            litryn_source_copy(source, revision, written.start, written.length, now) == LITRYN_OK &&
            !memcmp(now, spelled, written.length))
        {
            *out = plan;
            return LITRYN_OK;
        }
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, written, spelled,
                                           strlen(spelled)));
    }
    else if (written.length && part && parts == 1 && paint.length)
    {
        /* Its last part beside its paint: the record becomes that paint. */
        TRY(litryn_publish_object_plan_add(
            plan.edits, &plan.count, 12,
            (litryn_authored_origin){.start = stroke.start, .length = paint.start - stroke.start},
            NULL, 0));
        TRY(litryn_publish_object_plan_add(
            plan.edits, &plan.count, 12,
            (litryn_authored_origin){.start = paint.start + paint.length,
                                     .length =
                                         stroke.start + stroke.length - paint.start - paint.length},
            NULL, 0));
    }
    else if (written.length && (part ? parts == 1 : !parts))
    {
        /* A line's record with nothing left: the line's own default stroke. */
        litryn_authored_origin whole;
        litryn_authored_origin gone;
        TRY(litryn_publish_option_binding(source, revision, "stroke", stroke, &whole));
        TRY(litryn_publish_binding_removal(source, revision, whole, &gone));
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, gone, NULL, 0));
    }
    else if (written.length)
    {
        litryn_authored_origin gone;
        TRY(litryn_publish_binding_removal(source, revision, binding, &gone));
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12, gone, NULL, 0));
    }
    else if (fallback)
    {
        *out = plan; /* Not written, so already the default. */
        return LITRYN_OK;
    }
    else if (record)
    {
        /* After the record's last part. */
        snprintf(added, sizeof(added), compact ? ",%s:%s" : ", %s: %s", litryn_line_part_name(part),
                 spelled);
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                           (litryn_authored_origin){.start = last}, added,
                                           strlen(added)));
    }
    else if (stroke.length)
    {
        /* A bare paint becomes the record's paint. */
        snprintf(added, sizeof(added), compact ? ",%s:%s)" : ", %s: %s)",
                 litryn_line_part_name(part), spelled);
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                           (litryn_authored_origin){.start = stroke.start},
                                           compact ? "(paint:" : "(paint: ", compact ? 7 : 8));
        TRY(litryn_publish_object_plan_add(
            plan.edits, &plan.count, 12,
            (litryn_authored_origin){.start = stroke.start + stroke.length}, added, strlen(added)));
    }
    else
    {
        /* No stroke written: its black stroke gains the part, first of the shape's options. */
        const litryn_publish_option_place place = litryn_publish_first_option(g->whole, compact);
        snprintf(added, sizeof(added), compact ? "%sstroke:(%s:%s)%s" : "%sstroke: (%s: %s)%s",
                 place.before, litryn_line_part_name(part), spelled, place.after);
        TRY(litryn_publish_object_plan_add(plan.edits, &plan.count, 12,
                                           (litryn_authored_origin){.start = place.start}, added,
                                           strlen(added)));
    }
    TRY(litryn_publish_object_plan_finish(source, plan.edits, plan.count, bytes, capacity));
    *out = plan;
    return LITRYN_OK;
}

litryn_result litryn_publishing_graphic_line(const litryn_publishing *p,
                                             const litryn_source *source, litryn_source_id id,
                                             litryn_u64 revision, const char *graphic,
                                             unsigned part, const char *value, char *bytes,
                                             size_t capacity, litryn_publishing_graphic_plan *out,
                                             bool compact)
{
    if (!litryn_publish_mutation_source(p, source, id, revision) || !graphic || !value || !bytes ||
        !out || part < 1 || part >= LITRYN_LINE_PARTS - 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = litryn_publish_leaf_named(p, LITRYN_PUBLISHING_NODE_GRAPHIC, graphic);
    if (at == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_graphic *g = (const litryn_publishing_graphic *)p->graphics.data + at;
    if (g->node == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* No object of the tree draws it. */
    }
    return litryn_publish_line_part_edit(p, source, revision, g, parts_of(p, g).line, part, value,
                                         bytes, capacity, out, compact, false);
}

/* A new option `name: spelled` in a command's option list, after its subject, as compact or
 * readable as the caller asks, or in a list of its own where the command has none; `scratch` holds
 * its bytes until the plan is finished. */
litryn_result litryn_publish_option_add(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin list, const char *name,
                                        const char *spelled, bool compact, char *scratch,
                                        size_t size, litryn_publishing_graphic_plan *plan)
{
    if (!list.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Written nowhere: a list follows its name. */
    }
    if (list.length <= 2)
    {
        const litryn_publish_option_place place = litryn_publish_first_option(list, compact);
        const int n = snprintf(scratch, size, compact ? "%s%s:%s%s" : "%s%s: %s%s", place.before,
                               name, spelled, place.after);
        return n < 0 || (size_t)n >= size
                   ? LITRYN_ERROR_LIMIT
                   : litryn_publish_object_plan_add(plan->edits, &plan->count, 12,
                                                    (litryn_authored_origin){.start = place.start},
                                                    scratch, (size_t)n);
    }
    size_t at = list.start + 1;
    bool closing = false;
    TRY(litryn_publish_after_subject(source, revision, list, &at, &closing));
    /* After a subject's comma, past the spaces written after it: `\\litryn_publish_frame(note, x:
     * 3in` takes
     * `\\litryn_publish_frame(note, fill: sand, x: 3in`, its own spacing kept on both sides. */
    for (unsigned char b = 0; !closing && at > list.start + 1 && at < list.start + list.length &&
                              litryn_source_copy(source, revision, at, 1, &b) == LITRYN_OK &&
                              (b == ' ' || b == '\t');)
    {
        ++at;
    }
    const int n = closing ? snprintf(scratch, size, compact ? ",%s:%s" : ", %s: %s", name, spelled)
                          : snprintf(scratch, size, compact ? "%s:%s," : "%s: %s, ", name, spelled);
    if (n < 0 || (size_t)n >= size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_publish_object_plan_add(
        plan->edits, &plan->count, 12, (litryn_authored_origin){.start = at}, scratch, (size_t)n);
}

/* Whether a written value already reads exactly `spelled`, refusing a comment inside it. */
/* Whether a span's bytes are `bytes`, read where they lie, however long. */
typedef struct source_compare
{
    const char *bytes;
    bool same;
} source_compare;

static litryn_result compare_source(void *user, const unsigned char *bytes, size_t count)
{
    source_compare *c = user;
    c->same = c->same && !memcmp(c->bytes, bytes, count);
    c->bytes += count;
    return LITRYN_OK;
}

litryn_result litryn_publish_source_is(const litryn_source *source, litryn_u64 revision,
                                       litryn_authored_origin span, const char *bytes,
                                       size_t length, bool *same)
{
    source_compare compare = {.bytes = bytes, .same = span.length == length};
    if (compare.same && length)
    {
        TRY(litryn_source_visit(source, revision, span.start, span.length, compare_source,
                                &compare));
    }
    *same = compare.same;
    return LITRYN_OK;
}

litryn_result litryn_publish_value_is(const litryn_source *source, litryn_u64 revision,
                                      litryn_authored_origin value, const char *spelled, bool *same)
{
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, value.start, value.length,
                            litryn_publish_scan_comment, &scan));
    if (scan.found)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_publish_source_is(source, revision, value, spelled, strlen(spelled), same);
}

/* One option of a box: `spelled` replacing its written value, added where none is written, or
 * with `remove` the whole option taken out (nothing when not written). */
litryn_result litryn_publish_box_option(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin list, const char *name,
                                        litryn_authored_origin written, const char *spelled,
                                        bool remove, bool compact, char *scratch, size_t size,
                                        litryn_publishing_graphic_plan *plan)
{
    if (remove)
    {
        if (!written.length)
        {
            return LITRYN_OK;
        }
        bool same = false;
        TRY(litryn_publish_value_is(source, revision, written, "", &same));
        litryn_authored_origin binding;
        litryn_authored_origin gone;
        TRY(litryn_publish_option_binding(source, revision, name, written, &binding));
        TRY(litryn_publish_option_removal(source, revision, binding, &gone));
        return litryn_publish_object_plan_add(plan->edits, &plan->count, 12, gone, NULL, 0);
    }
    if (!written.length)
    {
        return litryn_publish_option_add(source, revision, list, name, spelled, compact, scratch,
                                         size, plan);
    }
    bool same = false;
    TRY(litryn_publish_value_is(source, revision, written, spelled, &same));
    return same ? LITRYN_OK
                : litryn_publish_object_plan_add(plan->edits, &plan->count, 12, written, spelled,
                                                 strlen(spelled));
}

/* Whether bytes are free of comments, refusing one. */
litryn_result litryn_publish_no_comment(const litryn_source *source, litryn_u64 revision,
                                        litryn_authored_origin span)
{
    comment_scan scan = {0};
    TRY(litryn_source_visit(source, revision, span.start, span.length, litryn_publish_scan_comment,
                            &scan));
    return scan.found ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}
