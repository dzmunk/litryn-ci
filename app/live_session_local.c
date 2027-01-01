#include "authored_reuse.h"
#include "content_realize.h"
#include "live_session_internal.h"
#include <string.h>

/* What the edits inside a story's text since the last publication state to the next evaluation
 * (litryn_document_change), each added to those before it. */

/* Where a change's splices are passed: the first that may meet the next splice composed, and the
 * growth in items and bytes of those before it. Zero: the start. */
typedef struct compose_cursor
{
    size_t index, items, bytes;
} compose_cursor;

/* Splice `e`, its items and bytes numbered as they stand now (e.first, e.start) and as many as it
 * replaced (e.was, e.end - e.start), composed into a change's splices, which are in the numbering
 * of its `since`, in order and apart: every splice it meets or touches is joined with it into one,
 * replacing every item and byte from the first's to the last's end, searched from `cursor`
 * (compose_cursor). */
static litryn_result compose(litryn_vector *splices, litryn_content_splice e,
                             compose_cursor *cursor)
{
    litryn_content_splice *x = splices->data;
    const size_t n = splices->length;
    /* The growth of items and bytes of the splices before the one at hand (modular: exact). */
    size_t items = cursor->items;
    size_t bytes = cursor->bytes;
    size_t a = cursor->index;
    while (a < n && x[a].first + items + x[a].made < e.first &&
           x[a].start + bytes + x[a].length < e.start)
    {
        items += x[a].made - x[a].was;
        bytes += x[a].length - (x[a].end - x[a].start);
        ++a;
    }
    /* The joined ones: [a, b), each beginning at or before its end in items or bytes. */
    size_t b = a;
    size_t grown = items;
    size_t grown_bytes = bytes;
    while (b < n && (x[b].first + grown <= e.first + e.was || x[b].start + grown_bytes <= e.end))
    {
        grown += x[b].made - x[b].was;
        grown_bytes += x[b].length - (x[b].end - x[b].start);
        ++b;
    }
    /* Where the joined splice begins and ends, now and then: at the first joined one's start when
     * it begins no later, else in the stretch before it; at the last's end when it ends no
     * earlier, else in the stretch past it, moved by every joined one's growth. */
    const bool item_first = b > a && x[a].first + items <= e.first;
    const bool byte_first = b > a && x[a].start + bytes <= e.start;
    const size_t low = item_first ? x[a].first + items : e.first;
    const size_t was_low = item_first ? x[a].first : e.first - items;
    const size_t byte_low = byte_first ? x[a].start + bytes : e.start;
    const size_t was_byte_low = byte_first ? x[a].start : e.start - bytes;
    const litryn_content_splice *z = b > a ? &x[b - 1] : NULL;
    const size_t z_items = z ? grown - (z->made - z->was) : 0;
    const size_t z_bytes = z ? grown_bytes - (z->length - (z->end - z->start)) : 0;
    const bool item_last = z && z->first + z_items + z->made >= e.first + e.was;
    const bool byte_last = z && z->start + z_bytes + z->length >= e.end;
    const size_t high = item_last ? z->first + z_items + z->made : e.first + e.was;
    const size_t was_high = item_last ? z->first + z->was : high - grown;
    const size_t byte_high = byte_last ? z->start + z_bytes + z->length : e.end;
    const size_t was_byte_high = byte_last ? z->end : byte_high - grown_bytes;
    const litryn_content_splice joined = {.first = was_low,
                                          .was = was_high - was_low,
                                          .made = high - low - e.was + e.made,
                                          .start = was_byte_low,
                                          .end = was_byte_high,
                                          .length =
                                              byte_high - byte_low - (e.end - e.start) + e.length};
    *cursor = (compose_cursor){a, items, bytes};
    if (b == a)
    {
        /* Room for one more, then the later ones moved up by one. */
        const litryn_result r = litryn_vector_append(splices, &joined, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
        x = splices->data;
        memmove(x + a + 1, x + a, (n - a) * sizeof(*x));
        x[a] = joined;
        return LITRYN_OK;
    }
    x[a] = joined;
    memmove(x + a + 1, x + b, (n - b) * sizeof(*x));
    splices->length = n - (b - a) + 1;
    return LITRYN_OK;
}

/* Where the change's last splice ends now: the edit's end. */
static size_t change_end(const litryn_live_session *s)
{
    const litryn_content_splice *x = s->change_splices.data;
    size_t bytes = 0;
    for (size_t k = 0; k + 1 < s->change_splices.length; ++k)
    {
        bytes += x[k].length - (x[k].end - x[k].start);
    }
    const litryn_content_splice *l = &x[s->change_splices.length - 1];
    return l->start + bytes + l->length;
}

size_t litryn_live_exact_sources(const litryn_live_session *s,
                                 const litryn_document_request *request,
                                 litryn_native_exact_source out[LITRYN_LIVE_EXACT_SOURCES])
{
    size_t count = 0;
    const bool stated =
        s->change.stated && s->change_splices.length && s->change.revision == request->revision;
    if (stated || s->edit_revision == request->revision)
    {
        const size_t end = stated ? change_end(s) : s->edit_end;
        out[count++] = (litryn_native_exact_source){end, end};
    }
    const litryn_authored_edit_post_selection *post = &s->post;
    if (post->revision != request->revision ||
        post->source_id.value != request->document.source_id.value)
    {
        return count;
    }
    const size_t end = post->start + post->length;
    out[count++] = (litryn_native_exact_source){post->start, post->start};
    out[count++] = (litryn_native_exact_source){end, end};
    if (post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED || post->selected)
    {
        out[count++] = (litryn_native_exact_source){post->restored_start,
                                                    post->restored_start + post->restored_length};
    }
    return count;
}

/* An edit the authored update made as splices inside a story's text adds each to the change it
 * continues, in the same root child (compose). Any other edit ends it until the
 * next publication states anew. */
void litryn_live_change_follow(litryn_live_session *s, const litryn_text_transition *t,
                               const litryn_authored_update_measurement *work)
{
    litryn_document_change *change = &s->change;
    const bool splice = work->body_spliced && work->full_lower_calls == 0 && work->body_span_count;
    if (!change->stated || change->revision != t->old_revision || !splice || !t->count ||
        (s->change_splices.length && change->root_child != work->body_story))
    {
        change->stated = false;
        return;
    }
    /* Each span's items and the bytes its changes changed, numbered as things stand after the
     * spans before it (modular: exact). */
    size_t items = 0;
    size_t bytes = 0;
    compose_cursor cursor = {0};
    for (size_t k = 0; k < work->body_span_count; ++k)
    {
        const litryn_authored_body_span *span = &work->body_spans[k];
        const litryn_text_change *first = &t->changes[span->change_first];
        const litryn_text_change *last = &t->changes[span->change_first + span->change_count - 1];
        const size_t old_end = last->old_start + last->old_length;
        size_t length = old_end - first->old_start;
        for (size_t i = 0; i < span->change_count; ++i)
        {
            length += first[i].new_length - first[i].old_length;
        }
        const litryn_content_splice e = {.first = span->first + items,
                                         .was = span->count,
                                         .made = span->made,
                                         .start = first->old_start + bytes,
                                         .end = old_end + bytes,
                                         .length = length};
        if (compose(&s->change_splices, e, &cursor) != LITRYN_OK)
        {
            change->stated = false;
            return;
        }
        items += span->made - span->count;
        bytes += length - (old_end - first->old_start);
    }
    change->root_child = work->body_story;
    change->revision = t->new_revision;
}

litryn_document_change litryn_live_change_at(const litryn_live_session *s, litryn_u64 revision,
                                             litryn_u64 files)
{
    if (!s->change.stated || s->change.revision != revision || s->change_files != files)
    {
        return (litryn_document_change){0};
    }
    litryn_document_change change = s->change;
    change.splices = s->change_splices.data;
    change.splice_count = s->change_splices.length;
    return change;
}
