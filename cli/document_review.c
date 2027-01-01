#include "document_tools.h"
#include "png_header.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

/* The original and candidate own every byte. Keep both ranges so a client can see exactly
 * what was checked, and a later write can use only those replacements. */
typedef struct change
{
    size_t number, text;
    size_t start, length;
    size_t at, replacement;
    size_t first, last; /* Original source lines in the checked revision. */
} change;

void litryn_proposal_destroy(litryn_proposal *p)
{
    litryn_platform_proof_release(&p->proof, p->comparison.data);
    litryn_vector_destroy(&p->comparison);
    litryn_watch_destroy(&p->resources);
    litryn_vector_destroy(&p->pages.ranges);
    litryn_vector_destroy(&p->pages.by_number);
    litryn_vector_destroy(&p->original);
    litryn_vector_destroy(&p->candidate);
    litryn_vector_destroy(&p->changes);
    *p = (litryn_proposal){0};
}

/* Even a document with problems opens for reading and repair. With no complete before
 * pages, every page in the first successful proof counts as changed. */
void litryn_tool_baseline(litryn_tool_document *d)
{
    if (d->compared != d->revision)
    {
        litryn_vector_destroy(&d->pages);
        litryn_trial_compile before = {.scope = &d->scope, .bytes = &d->bytes, .pages = &d->pages};
        if (!litryn_compile_trial(d->path, &before))
        {
            litryn_vector_destroy(&d->pages);
        }
        d->compared = d->revision;
    }
}

static const unsigned char *data(const litryn_vector *v)
{
    return v->length ? v->data : (const unsigned char *)"";
}

static bool boundary(const litryn_vector *bytes, size_t at)
{
    return at >= bytes->length || (data(bytes)[at] & 0xc0u) != 0x80u;
}

static size_t line_breaks(const litryn_vector *bytes, size_t from, size_t to)
{
    const unsigned char *s = data(bytes);
    size_t count = 0;
    for (size_t i = from; i < to && i < bytes->length; ++i)
    {
        count += s[i] == '\n' || (s[i] == '\r' && (i + 1 == bytes->length || s[i + 1] != '\n'));
    }
    return count;
}

/* Quoting a unique passage is enough. On ambiguity show the first matches with
 * one-based source lines and the exact start bytes a client can use to choose one. */
static bool locate(const litryn_vector *bytes, const litryn_vector *old, size_t *at, size_t number,
                   litryn_json_writer *w)
{
    if (!old->length)
    {
        *at = 0;
        if (w && bytes->length)
        {
            litryn_json_put(w, "Change %zu needs a start byte for an insertion.", number);
        }
        return !bytes->length;
    }
    const unsigned char *s = data(bytes);
    const unsigned char *part = data(old);
    size_t matches[12];
    size_t count = 0;
    for (size_t i = 0; old->length <= bytes->length - i; ++i)
    {
        if (s[i] == part[0] && !memcmp(s + i, part, old->length))
        {
            if (!w && count)
            {
                return false;
            }
            if (count == sizeof(matches) / sizeof(*matches))
            {
                ++count;
                break;
            }
            matches[count++] = i;
        }
    }
    if (count == 1)
    {
        *at = matches[0];
        return true;
    }
    if (w && !count)
    {
        litryn_json_put(w, "Change %zu — old text not found.", number);
    }
    else if (w)
    {
        litryn_json_put(w, "Change %zu — old text found several times. Give a start byte.", number);
        size_t line = 1;
        size_t from = 0;
        for (size_t i = 0; i < count; ++i)
        {
            if (i == sizeof(matches) / sizeof(*matches))
            {
                litryn_json_put(w, "\nMore matches follow.");
                break;
            }
            line += line_breaks(bytes, from, matches[i]);
            from = matches[i];
            litryn_json_put(w, "\nline %zu, byte %zu", line, matches[i]);
        }
    }
    return false;
}

static bool identify(litryn_tool_document *d, const litryn_json *json, size_t item,
                     litryn_vector *old, litryn_json_writer *w)
{
    const size_t number = d->pending.changes.length + 1;
    const size_t start = litryn_json_member(json, item, "start");
    const size_t end = litryn_json_member(json, item, "end");
    const size_t replacement = litryn_json_member(json, item, "new");
    const size_t fields = 2u + (start != LITRYN_JSON_NONE) + (end != LITRYN_JSON_NONE);
    old->length = 0;
    if (litryn_json_kind_of(json, item) != LITRYN_JSON_OBJECT ||
        ((const litryn_json_value *)json->values.data)[item].count != fields ||
        litryn_json_kind_of(json, replacement) != LITRYN_JSON_STRING ||
        litryn_json_text(json, litryn_json_member(json, item, "old"), old) != LITRYN_OK)
    {
        litryn_json_put(
            w,
            "Change %zu needs old and new strings and takes only start and end as optional fields.",
            number);
        return false;
    }
    size_t at = 0;
    size_t to = 0;
    const litryn_vector *s = &d->bytes;
    if (start == LITRYN_JSON_NONE)
    {
        if (!locate(s, old, &at, number, w))
        {
            return false;
        }
    }
    else if (!litryn_json_whole(json, start, &at) || at > s->length)
    {
        litryn_json_put(w, "Change %zu needs a start byte within 0..%zu.", number, s->length);
        return false;
    }
    if (!boundary(s, at))
    {
        litryn_json_put(w, "Change %zu splits a UTF-8 character at byte %zu.", number, at);
        return false;
    }
    if (old->length > s->length - at || memcmp(data(s) + at, data(old), old->length) ||
        !boundary(s, at + old->length))
    {
        litryn_json_put(w, "Change %zu — old text not found at byte %zu.", number, at);
        return false;
    }
    if (end != LITRYN_JSON_NONE && (!litryn_json_whole(json, end, &to) || to != at + old->length))
    {
        litryn_json_put(w, "Change %zu — old text ends at byte %zu. Give that end or omit it.",
                        number, at + old->length);
        return false;
    }
    const change c = {.number = number, .text = replacement, .start = at, .length = old->length};
    return litryn_vector_append(&d->pending.changes, &c, 1) == LITRYN_OK;
}

/* Insertions at a boundary precede the text starting there. Keep their request order. */
static int by_start(const void *a, const void *b)
{
    const change *x = a;
    const change *y = b;
    if (x->start != y->start)
    {
        return x->start < y->start ? -1 : 1;
    }
    if (!x->length != !y->length)
    {
        return x->length ? 1 : -1;
    }
    return (x->number > y->number) - (x->number < y->number);
}

static bool proposal(litryn_tool_document *d, const litryn_json *json, size_t edits,
                     litryn_json_writer *w)
{
    litryn_proposal *p = &d->pending;
    litryn_vector old = {0};
    if (edits != LITRYN_JSON_NONE && litryn_json_kind_of(json, edits) != LITRYN_JSON_ARRAY)
    {
        litryn_json_put(w, "Give edits as an array of changes.");
        return false;
    }
    bool ok = litryn_vector_init(&p->changes, d->allocator, sizeof(change), _Alignof(change)) ==
                  LITRYN_OK &&
              litryn_vector_init(&p->candidate, d->allocator, 1, 1) == LITRYN_OK &&
              litryn_vector_init(&old, d->allocator, 1, 1) == LITRYN_OK;
    for (size_t i = litryn_json_first(json, edits); ok && i != LITRYN_JSON_NONE;
         i = litryn_json_next(json, edits, i))
    {
        ok = identify(d, json, i, &old, w);
    }
    litryn_vector_destroy(&old);
    if (!ok)
    {
        return false;
    }
    change *all = p->changes.data;
    if (p->changes.length > 1)
    {
        qsort(all, p->changes.length, sizeof(*all), by_start);
    }
    size_t from = 0;
    size_t line = 1;
    for (size_t i = 0; i < p->changes.length; ++i)
    {
        change *c = &all[i];
        if (c->start < from)
        {
            litryn_json_put(w, "Change %zu overlaps change %zu at byte %zu.", c->number,
                            all[i - 1].number, c->start);
            return false;
        }
        c->first = line + line_breaks(&d->bytes, from, c->start);
        const size_t last = c->start + (c->length ? c->length - 1 : 0);
        c->last = c->first + line_breaks(&d->bytes, c->start, last);
        line = c->last + line_breaks(&d->bytes, last, c->start + c->length);
        if (litryn_vector_append(&p->candidate, data(&d->bytes) + from, c->start - from) !=
            LITRYN_OK)
        {
            return false;
        }
        c->at = p->candidate.length;
        if (litryn_json_text(json, c->text, &p->candidate) != LITRYN_OK)
        {
            return false;
        }
        c->replacement = p->candidate.length - c->at;
        from = c->start + c->length;
    }
    return litryn_vector_append(&p->candidate, data(&d->bytes) + from, d->bytes.length - from) ==
           LITRYN_OK;
}

enum
{
    PASSAGE_LINES = 20
};

static void line_range(litryn_json_writer *w, size_t first, size_t last)
{
    litryn_json_put(w, "%zu", first);
    if (last != first)
    {
        litryn_json_put(w, "–%zu", last);
    }
}

/* Count the lines a client can display, including separators inside one source line.
 * A final line ending ends the preceding line. */
static size_t passage_line(const unsigned char *s, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        if (s[i] == '\r')
        {
            return i + 1 + (i + 1 < length && s[i + 1] == '\n');
        }
        if (s[i] == '\n' || s[i] == '\v' || s[i] == '\f')
        {
            return i + 1;
        }
        const size_t end = litryn_utf8_line_end_at(s + i, length - i);
        if (end)
        {
            return i + end;
        }
    }
    return length;
}

static size_t passage_lines(const unsigned char *s, size_t length)
{
    size_t lines = 0;
    for (size_t i = 0; i < length; i += passage_line(s + i, length - i))
    {
        ++lines;
    }
    return lines;
}

/* Indent every line of document text, keeping the checked bytes in both views. */
static void passage(litryn_json_writer *w, const unsigned char *s, size_t length, size_t limit)
{
    if (!length)
    {
        litryn_json_put(w, " (empty)");
        return;
    }
    if (limit < length)
    {
        const size_t lines = passage_lines(s, length);
        if (lines > limit)
        {
            const size_t left = lines - limit;
            litryn_json_put(w, " (%zu line%s left out)", left, left == 1 ? "" : "s");
        }
    }
    litryn_json_put(w, "\n");
    for (size_t at = 0; at < length && limit; --limit)
    {
        const size_t n = passage_line(s + at, length - at);
        litryn_json_put(w, "    ");
        litryn_json_bytes(w, s + at, n);
        at += n;
    }
}

static void passages(const litryn_vector *source, const litryn_proposal *p, litryn_json_writer *w,
                     size_t limit)
{
    const change *all = p->changes.data;
    for (size_t i = 0; i < p->changes.length; ++i)
    {
        const change *c = &all[i];
        litryn_json_put(w, "%sChange %zu on line%s ", i ? "\n\n" : "", i + 1,
                        c->first == c->last ? "" : "s");
        line_range(w, c->first, c->last);
        litryn_json_put(w, "\nOld text");
        passage(w, data(source) + c->start, c->length, limit);
        litryn_json_put(w, "\nNew text");
        passage(w, data(&p->candidate) + c->at, c->replacement, limit);
    }
}

/* The comparison shares the lifetime of the PDF, including for a client without forms.
 * Use the reply buffer as scratch before returning the same changes to the caller. */
static bool save_comparison(litryn_tool_document *d, litryn_json_writer *w)
{
    litryn_proposal *p = &d->pending;
    const char *pdf = p->proof.data;
    const char *slash = litryn_platform_last_separator(pdf);
    litryn_vector path = {0};
    static const char name[] = "review.txt";
    if (!slash || litryn_vector_init(&path, d->allocator, 1, 1) != LITRYN_OK ||
        litryn_vector_append(&path, pdf, (size_t)(slash - pdf) + 1) != LITRYN_OK ||
        litryn_vector_append(&path, name, sizeof(name)) != LITRYN_OK)
    {
        litryn_vector_destroy(&path);
        return false;
    }
    const size_t at = w->out->length;
    passages(&d->bytes, p, w, SIZE_MAX);
    litryn_json_put(w, "\n");
    const bool saved =
        w->status == LITRYN_OK &&
        litryn_platform_replace_file(path.data, data(w->out) + at, w->out->length - at, NULL, NULL);
    w->out->length = at;
    if (!saved)
    {
        litryn_vector_destroy(&path);
        return false;
    }
    p->comparison = path;
    return true;
}

static void show_changes(const litryn_tool_document *d, litryn_json_writer *w)
{
    const litryn_proposal *p = &d->pending;
    const change *all = p->changes.data;
    litryn_json_put(w, "[");
    for (size_t i = 0; i < p->changes.length; ++i)
    {
        const change *c = &all[i];
        litryn_json_put(w, "%s{\"start\":%zu,\"end\":%zu,\"old\":", i ? "," : "", c->start,
                        c->start + c->length);
        litryn_json_string(w, data(&d->bytes) + c->start, c->length);
        litryn_json_put(w, ",\"new\":");
        litryn_json_string(w, data(&p->candidate) + c->at, c->replacement);
        litryn_json_put(w, "}");
    }
    litryn_json_put(w, "]");
}

bool litryn_tool_check(litryn_tool_document *d, const litryn_json *json, size_t args,
                       litryn_json_writer *w)
{
    litryn_proposal *p = &d->pending;
    litryn_proposal_destroy(p);
    static const char reminder[] = "The saved file is unchanged. For another check, send all edits "
                                   "against the saved revision.";
    if (!litryn_json_whole(json, litryn_json_member(json, args, "revision"), &p->revision) ||
        p->revision != d->revision)
    {
        litryn_json_put(w, "The revision changed. Read the affected part again. Send all edits "
                           "against the new saved revision.");
        return false;
    }
    if (!proposal(d, json, litryn_json_member(json, args, "edits"), w))
    {
        if (!w->out->length)
        {
            litryn_json_put(w, "Could not prepare the changes.");
        }
        litryn_json_put(w, " The saved file is unchanged. Copy the old text from read and send "
                           "all edits again against the saved revision.");
        litryn_proposal_destroy(p);
        return false;
    }
    if (d->serial == SIZE_MAX || litryn_watch_init(&p->resources, d->allocator) != LITRYN_OK ||
        !litryn_platform_proof_path(d->allocator, &p->proof))
    {
        litryn_json_put(w, "Cannot reserve a temporary PDF. %s", reminder);
        litryn_proposal_destroy(p);
        return false;
    }
    litryn_tool_baseline(d);
    litryn_vector pages = {0};
    litryn_trial_compile after = {.scope = &d->scope,
                                  .bytes = &p->candidate,
                                  .pages = &pages,
                                  .resources = &p->resources,
                                  .diagnostics = w,
                                  .proof = p->proof.data};
    litryn_json_put(w, "{\"revision\":%zu,\"reminder\":", d->revision);
    litryn_json_quoted(w, reminder);
    litryn_json_put(w, ",\"problems\":");
    const bool ok = litryn_compile_trial(d->path, &after);
    if (ok && (!litryn_platform_link_status(p->proof.data, &p->proof_status) ||
               p->proof_status.kind != LITRYN_PLATFORM_REGULAR))
    {
        w->out->length = 0;
        litryn_json_put(w, "Cannot find the checked PDF. %s", reminder);
        litryn_vector_destroy(&pages);
        litryn_proposal_destroy(p);
        return false;
    }
    if (ok && p->changes.length && !save_comparison(d, w))
    {
        w->out->length = 0;
        litryn_json_put(w, "Cannot save the comparison beside the PDF. %s", reminder);
        litryn_vector_destroy(&pages);
        litryn_proposal_destroy(p);
        return false;
    }
    if (ok)
    {
        p->trial = ++d->serial;
        litryn_json_put(w, ",\"ok\":true,\"trial\":%zu,\"changes\":", p->trial);
        show_changes(d, w);
        litryn_json_put(w, ",\"pdf\":");
        litryn_json_quoted(w, p->proof.data);
        if (p->comparison.length)
        {
            litryn_json_put(w, ",\"comparison\":");
            litryn_json_quoted(w, p->comparison.data);
        }
        if (w->status == LITRYN_OK)
        {
            w->status = litryn_trial_pages(&p->pages, &d->pages, &pages);
        }
        litryn_json_put(w, ",\"pageCount\":%zu,\"changedPages\":%zu,\"pages\":[", pages.length,
                        p->pages.changed);
        for (size_t i = 0; i < p->pages.count; ++i)
        {
            litryn_json_put(w, "%s%zu", i ? "," : "", p->pages.numbers[i]);
        }
        litryn_json_put(w, "]}");
    }
    else
    {
        litryn_json_put(w, ",\"ok\":false,\"pdf\":null,\"pages\":[]}");
    }
    litryn_vector_destroy(&pages);
    if (!ok || w->status != LITRYN_OK)
    {
        litryn_proposal_destroy(p);
        return false;
    }
    return true;
}

/* An independent writer has no edit journal here. Keep changes in a common prefix or
 * suffix. In the middle, require the entire containing line or lines to be unique and
 * unchanged. Never move an insertion to a guessed position. */
static bool position(const litryn_vector *old, const litryn_vector *now, const change *c,
                     size_t prefix, size_t suffix, size_t *at)
{
    const size_t tail = old->length - c->start;
    const bool left = c->length ? prefix >= c->start + c->length : prefix > c->start;
    const bool right = c->length ? suffix >= tail : suffix > tail;
    if (left || right)
    {
        *at = left ? c->start : now->length - tail;
        return !(left && right && old->length != now->length);
    }
    if (!c->length)
    {
        return false;
    }
    size_t start = c->start;
    size_t end = start + c->length;
    const unsigned char *s = data(old);
    while (start && s[start - 1] != '\n' && s[start - 1] != '\r')
    {
        --start;
    }
    while (end < old->length && s[end] != '\n' && s[end] != '\r')
    {
        ++end;
    }
    const litryn_vector lines = {.data = (unsigned char *)old->data + start, .length = end - start};
    size_t here = 0;
    if (!locate(old, &lines, &here, 0, NULL) || !locate(now, &lines, &here, 0, NULL))
    {
        return false;
    }
    *at = here + (c->start - start);
    return true;
}

static bool rebase(const litryn_tool_document *d, litryn_vector *out, litryn_json_writer *w)
{
    const litryn_proposal *p = &d->pending;
    const litryn_vector *old = &p->original;
    const litryn_vector *now = &d->bytes;
    const size_t common = old->length < now->length ? old->length : now->length;
    size_t prefix = 0;
    size_t suffix = 0;
    while (prefix < common && data(old)[prefix] == data(now)[prefix])
    {
        ++prefix;
    }
    while (suffix < common &&
           data(old)[old->length - 1 - suffix] == data(now)[now->length - 1 - suffix])
    {
        ++suffix;
    }
    if (litryn_vector_init(out, d->allocator, 1, 1) != LITRYN_OK)
    {
        return false;
    }
    size_t from = 0;
    const change *changes = p->changes.data;
    for (size_t i = 0; i < p->changes.length; ++i)
    {
        const change *c = &changes[i];
        size_t at;
        if (!position(old, now, c, prefix, suffix, &at) || at > now->length ||
            c->length > now->length - at || !boundary(now, at) || !boundary(now, at + c->length) ||
            memcmp(data(now) + at, data(old) + c->start, c->length))
        {
            if (!c->length)
            {
                litryn_json_put(w, "Change %zu — the insertion point changed.", c->number);
                return false;
            }
            /* A remaining match alone does not establish that it is the original passage. */
            const litryn_vector passage = {.data = (unsigned char *)old->data + c->start,
                                           .length = c->length};
            if (locate(now, &passage, &at, c->number, w))
            {
                litryn_json_put(w, "Change %zu — the surrounding passage changed.", c->number);
            }
            return false;
        }
        if (at < from)
        {
            litryn_json_put(w, "Change %zu would overlap or precede change %zu after the save.",
                            c->number, changes[i - 1].number);
            return false;
        }
        if (litryn_vector_append(out, data(now) + from, at - from) != LITRYN_OK ||
            litryn_vector_append(out, data(&p->candidate) + c->at, c->replacement) != LITRYN_OK)
        {
            return false;
        }
        from = at + c->length;
    }
    return litryn_vector_append(out, data(now) + from, now->length - from) == LITRYN_OK;
}

static void page_note(const litryn_proposal *p, bool changed, litryn_json_writer *w)
{
    if (!p->shown || changed)
    {
        litryn_json_put(w, "The AI was shown no pages");
    }
    else if (!p->pages.changed)
    {
        litryn_json_put(w, "The AI was shown %zu unchanged page%s", p->shown,
                        p->shown == 1 ? "" : "s");
    }
    else if (p->shown_changed < p->pages.changed)
    {
        litryn_json_put(w, "The AI was shown %zu of %zu changed page%s", p->shown_changed,
                        p->pages.changed, p->pages.changed == 1 ? "" : "s");
    }
    else if (p->pages.changed == 1)
    {
        litryn_json_put(w, "The AI was shown the changed page");
    }
    else
    {
        litryn_json_put(w, "The AI was shown all %zu changed pages", p->pages.changed);
    }
}

static bool same_proof(const litryn_proposal *p)
{
    litryn_platform_status now;
    return litryn_platform_link_status(p->proof.data, &now) &&
           litryn_platform_same_status(&p->proof_status, &now);
}

bool litryn_tool_page(litryn_tool_document *d, const litryn_json *json, size_t args,
                      litryn_json_writer *w)
{
    litryn_proposal *p = &d->pending;
    size_t number = 0;
    if (!p->trial)
    {
        litryn_json_put(w, "There is no current PDF. Run check first.");
        return false;
    }
    if (!litryn_json_whole(json, litryn_json_member(json, args, "page"), &number) || !number ||
        number > p->pages.by_number.length)
    {
        litryn_json_put(w, "Give a page number from 1 to %zu.", p->pages.by_number.length);
        return false;
    }
    litryn_png_refusal why;
    if (!same_proof(p) || !litryn_platform_proof_page(p->proof.data, number, w->out) ||
        !same_proof(p) || litryn_png_profile_read(w->out->data, w->out->length, &why) != LITRYN_OK)
    {
        w->out->length = 0;
        litryn_json_put(w,
                        "Could not show page %zu. This needs the checked PDF and pdftoppm "
                        "with PNG support on PATH. ",
                        number);
        page_note(p, d->revision != p->revision || p->resources_changed, w);
        litryn_json_put(w, ". You can still suggest the changes.");
        return false;
    }
    /* Count a delivered image once per proof. A following page can be unchanged. */
    litryn_proof_page *page = &((litryn_proof_page *)p->pages.by_number.data)[number - 1];
    if (!page->shown)
    {
        page->shown = true;
        ++p->shown;
        p->shown_changed += page->changed;
    }
    return true;
}

/* The first line has to stand on its own in a narrow window. Keep whole words at
 * the two ends of a replacement, even when they have several letters in common. */
static bool word_edge(unsigned char c)
{
    return c <= ' ' || c == '{' || c == '}' || c == '.' || c == ',';
}

static void excerpt(litryn_json_writer *w, const unsigned char *s, size_t length, size_t limit)
{
    litryn_json_put(w, "\"");
    size_t i = 0;
    while (i < length && limit)
    {
        const size_t n = litryn_utf8_scalar_at(s + i, length - i);
        if (!n)
        {
            break;
        }
        if (litryn_utf8_line_end_at(s + i, length - i) || s[i] == '\r' || s[i] == '\n')
        {
            litryn_json_put(w, "↵");
            i += n + (s[i] == '\r' && i + 1 < length && s[i + 1] == '\n');
        }
        else
        {
            if (s[i] < ' ' || s[i] == '"')
            {
                litryn_json_part(w, s + i, n);
            }
            else
            {
                litryn_json_bytes(w, s + i, n);
            }
            i += n;
        }
        --limit;
    }
    litryn_json_put(w, "%s\"", i < length ? "…" : "");
}

static void brief(litryn_json_writer *w, const unsigned char *old, size_t a,
                  const unsigned char *next, size_t b, size_t limit)
{
    if (!a || !b)
    {
        const size_t lines = passage_lines(a ? old : next, a ? a : b);
        litryn_json_put(w, "%s ", a ? "remove" : "add");
        if (lines > PASSAGE_LINES)
        {
            litryn_json_put(w, "%zu lines (%zu left out), ", lines, lines - PASSAGE_LINES);
            limit = 16;
        }
        else if (lines > 1)
        {
            litryn_json_put(w, "%zu lines, ", lines);
        }
        excerpt(w, a ? old : next, a ? a : b, limit);
        return;
    }
    size_t from = 0;
    size_t end = 0;
    for (size_t i = 0; i + 1 < a && i + 1 < b && old[i] == next[i]; ++i)
    {
        if (word_edge(old[i]))
        {
            from = i + 1;
        }
    }
    for (size_t i = 1; i < a - from && i < b - from && old[a - i] == next[b - i]; ++i)
    {
        if (word_edge(old[a - i]))
        {
            end = i;
        }
    }
    excerpt(w, old + from, a - from - end, limit);
    litryn_json_put(w, " → ");
    excerpt(w, next + from, b - from - end, limit);
}

static void summary(const litryn_vector *source, const litryn_proposal *p, litryn_json_writer *w)
{
    const change *all = p->changes.data;
    const size_t count = p->changes.length;
    litryn_json_put(w, "%zu change%s, line%s ", count, count == 1 ? "" : "s",
                    all[0].first == all[count - 1].last ? "" : "s");
    size_t shown = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (i && all[i].first == all[i - 1].first && all[i].last == all[i - 1].last)
        {
            continue;
        }
        if (shown == 4)
        {
            litryn_json_put(w, ", …");
            break;
        }
        litryn_json_put(w, "%s", shown ? ", " : "");
        line_range(w, all[i].first, all[i].last);
        ++shown;
    }
    for (size_t i = 0; i < count && i < 2; ++i)
    {
        const change *c = &all[i];
        litryn_json_put(w, "%s", i ? ", " : ": ");
        brief(w, data(source) + c->start, c->length, data(&p->candidate) + c->at, c->replacement,
              count == 1 ? 24 : 15);
    }
    if (count > 2)
    {
        litryn_json_put(w, ", …");
    }
}

static void proof_pages(const litryn_proposal *p, litryn_json_writer *w)
{
    /* A client may cut the line before the end of a long temporary path. */
    const char *pdf = p->proof.data;
    if (strlen(pdf) > 48)
    {
        litryn_json_put(w, "%s · ", litryn_platform_last_separator(pdf) + 1);
    }
    if (!p->pages.changed)
    {
        litryn_json_put(w, "No visible changes");
    }
    else
    {
        litryn_json_put(w, "Changed page%s ", p->pages.changed == 1 ? "" : "s");
        const litryn_changed_range *ranges = p->pages.ranges.data;
        for (size_t i = 0; i < p->pages.ranges.length; ++i)
        {
            litryn_json_put(w, "%s", i ? ", " : "");
            line_range(w, ranges[i].first, ranges[i].last);
        }
    }
    litryn_json_put(w, " · %s", pdf);
}

void litryn_tool_question(const litryn_tool_document *d, litryn_json_writer *w)
{
    const litryn_proposal *p = &d->pending;
    const litryn_vector *source = d->revision == p->revision ? &d->bytes : &p->original;
    const bool changed = d->revision != p->revision || p->resources_changed;
    summary(source, p, w);
    litryn_json_put(w, "\n");
    proof_pages(p, w);
    litryn_json_put(w, "\n");
    page_note(p, changed, w);
    litryn_json_put(w, " · Full comparison in %s",
                    litryn_platform_last_separator(p->comparison.data) + 1);
    if (changed)
    {
        litryn_json_put(
            w, "\nThe files changed after this preview. Litryn will check again before writing.");
    }
    litryn_json_put(w, "\n\n");
    passages(source, p, w, PASSAGE_LINES);
}

static bool write_suggestion(litryn_tool_document *d, litryn_vector *source, litryn_json_writer *w)
{
    const litryn_proposal *p = &d->pending;
    const bool changed = d->revision != p->revision || p->resources_changed;
    if (changed)
    {
        if (d->revision != p->revision && !rebase(d, source, w))
        {
            litryn_json_put(
                w, "\nNothing written. Copy the old text from read and send all edits again.");
            return false;
        }
        /* Check the whole document with the writer's intervening changes. Report the same
         * located problems on refusal. Only the original proof was shown. */
        litryn_trial_compile current = {.scope = &d->scope, .bytes = source, .diagnostics = w};
        litryn_json_put(w, "{\"written\":false,\"problems\":");
        if (!litryn_compile_trial(d->path, &current))
        {
            litryn_json_put(w, "}");
            return false;
        }
        w->out->length = 0;
    }
    if (d->bytes.length == source->length && !memcmp(data(&d->bytes), data(source), source->length))
    {
        litryn_json_put(w, "The trial contains no changes.");
        return false;
    }
    /* Prepare the receipt before the one observable replacement. */
    litryn_json_put(w, "{\"written\":true,\"revision\":%zu,\"changes\":%zu,\"rechecked\":%s",
                    d->revision + 1, p->changes.length, changed ? "true" : "false");
    if (!p->shown || changed || p->shown_changed < p->pages.changed)
    {
        litryn_json_put(w, ",\"note\":\"");
        page_note(p, changed, w);
        litryn_json_put(w, "\"");
    }
    litryn_json_put(w, "}");
    const litryn_platform_expected expected = {.status = d->status, .bytes = &d->bytes};
    if (w->status != LITRYN_OK ||
        !litryn_platform_replace_file(d->path, source->data, source->length, NULL, &expected))
    {
        w->out->length = 0;
        litryn_json_put(w, "The file changed or could not be replaced. Nothing written.");
        return false;
    }
    litryn_vector_destroy(&d->bytes);
    d->bytes = *source;
    *source = (litryn_vector){0};
    ++d->revision;
    litryn_proposal_destroy(&d->pending);
    return true;
}

bool litryn_tool_suggest(litryn_tool_document *d, const litryn_json *json, size_t args,
                         litryn_json_writer *w)
{
    size_t trial = 0;
    if (!litryn_json_whole(json, litryn_json_member(json, args, "trial"), &trial) || !trial ||
        trial != d->pending.trial || d->revision == SIZE_MAX)
    {
        litryn_json_put(w, "No such pending trial. Check the proposed changes again.");
        return false;
    }
    litryn_proposal *p = &d->pending;
    p->resources_changed |= litryn_watch_changed(&p->resources);
    const litryn_vector *source = d->revision == p->revision ? &d->bytes : &p->original;
    if (source->length == p->candidate.length &&
        !memcmp(data(source), data(&p->candidate), source->length))
    {
        litryn_json_put(w, "The trial contains no changes.");
        return false;
    }
    return true;
}

bool litryn_tool_apply(litryn_tool_document *d, litryn_json_writer *w)
{
    if (!litryn_tool_refresh(d) || d->revision == SIZE_MAX)
    {
        litryn_json_put(w, "The open document could not be read. Nothing written.");
        return false;
    }
    litryn_vector current = {0};
    d->pending.resources_changed |= litryn_watch_changed(&d->pending.resources);
    const bool ok = write_suggestion(
        d, d->revision == d->pending.revision ? &d->pending.candidate : &current, w);
    litryn_vector_destroy(&current);
    return ok;
}
