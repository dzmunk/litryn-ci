/* The links of text (EDITING "Links"): the words a selection has become one, a link that it reaches
 * or a caret stands in is changed or taken away whole (edit_format.h), and at a caret in other text
 * a new one says its target. */
#include "authored_value.h"
#include "command_names.h"
#include "live_session_opened.h"
#include "live_session_text_formats.h"
#include "source_form.h"

#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

typedef struct link_plan
{
    litryn_live_session *s;
    litryn_live_format_selection selected;
    native_selection proof; /* The page's selection. */
    bool compact;
    const char *target; /* As a person reads it, NULL to take links away, */
    size_t length;
    litryn_spelling written; /* and as source writes it. */
    litryn_live_edit_refusal refused;
    litryn_vector edits, bytes; /* Of the source as it stands. */
    litryn_authored_edit_post_selection post;
    bool made; /* They write a link where there was none: the caret goes behind it. */
} link_plan;

/* An id is written as a name and an address in quotes; what is neither is refused. */
static litryn_result target_write(link_plan *p)
{
    const unsigned char *const target = (const unsigned char *)p->target;
    const bool name = litryn_name_valid(target, p->length, false);
    bool valid = name || litryn_link_address(target, p->length);
    for (size_t i = 0; valid && i < p->length; ++i)
    {
        valid = target[i] >= 0x20 && target[i] != 0x7f;
    }
    if (!valid)
    {
        p->refused = LITRYN_LIVE_EDIT_REFUSAL_LINK_TARGET;
        return LITRYN_OK;
    }
    return name ? litryn_spelling_append(&p->written, p->target, p->length)
                : litryn_form_string(&p->written, p->target, p->length);
}

/* Why a change of the text's links is not made. */
static litryn_live_edit_refusal refusal_of(litryn_authored_edit_capability why)
{
    return why == LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT ? LITRYN_LIVE_EDIT_REFUSAL_PROBLEM
           : why == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA
               ? LITRYN_LIVE_EDIT_REFUSAL_LINK_COMMENT
               : LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE;
}

/* The links of the selected words of `t`, or that round its caret, planned to be changed; *none
 * where a caret stands in no link. */
static litryn_result words_plan(link_plan *p, const litryn_live_text_place *place,
                                litryn_format_text *t, bool *none)
{
    const litryn_format_change change = {.property = "target",
                                         .value = (const unsigned char *)p->written.bytes,
                                         .length = p->written.length,
                                         .mark = LITRYN_FORMAT_LINK,
                                         .on = p->target != NULL};
    const bool caret = place->start == place->end;
    bool stands;
    bool linked = false;
    bool taken = false;
    TRY(litryn_live_text_stands(place, t, &stands));
    TRY(stands ? litryn_format_text_change(t, &change) : LITRYN_OK);
    for (size_t i = 0; stands && i < t->pieces.length; ++i)
    {
        const litryn_format_piece *const piece = (const litryn_format_piece *)t->pieces.data + i;
        const bool takes = litryn_format_piece_takes(t, piece, &change);
        linked = linked || piece->linked;
        taken = taken || takes;
        p->made = p->made || (takes && !piece->linked && p->target);
    }
    *none = caret && !linked;
    if (*none || !taken || (!linked && !p->target))
    {
        p->refused = linked || (taken && !p->target) || caret
                         ? LITRYN_LIVE_EDIT_REFUSAL_LINK_NONE
                         : refusal_of(litryn_live_text_refusal(t));
        return LITRYN_OK;
    }
    size_t at[2];
    litryn_authored_edit_capability capability;
    TRY(litryn_live_text_edits(p->s, place, t, &change, &p->edits, &p->bytes, at, &capability));
    p->refused = capability == LITRYN_AUTHORED_EDIT_CAPABLE ? LITRYN_LIVE_EDIT_REFUSAL_NONE
                                                            : refusal_of(capability);
    p->post = (litryn_authored_edit_post_selection){
        .source_id = t->request.source_id,
        .start = at[0],
        .length = at[1] - at[0],
        .start_affinity = caret && p->selected.visual ? p->proof.source.start_affinity
                                                      : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        .kind = place->kinds[0],
        .end_kind = place->kinds[1]};
    p->post.end_affinity = caret ? p->post.start_affinity : p->post.end_affinity;
    return LITRYN_OK;
}

/* The body of the innermost link that a place of the source stands in, or with `outer` the call of
 * the outermost one; empty for none. */
static litryn_result link_at(litryn_live_session *s, const litryn_authored_result *authored,
                             size_t at, bool outer, litryn_authored_origin *out)
{
    litryn_authored_handle root;
    litryn_vector held;
    *out = (litryn_authored_origin){0};
    TRY(litryn_authored_result_root_content(authored, &root));
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                           _Alignof(litryn_authored_held_body)));
    litryn_result r = litryn_authored_held_bodies(authored, root, at, &held);
    const litryn_authored_held_body *const bodies = held.data;
    for (size_t k = 0; r == LITRYN_OK && k < held.length && !out->length; ++k)
    {
        const litryn_authored_held_body body = bodies[outer ? k : held.length - 1 - k];
        litryn_authored_construct_info info;
        r = litryn_authored_result_construct(authored, body.call, &info);
        if (r == LITRYN_OK && info.core_form == LITRYN_AUTHORED_CORE_LINK)
        {
            r = litryn_edit_node_whole(authored, outer ? body.call : body.body, out);
        }
    }
    litryn_vector_destroy(&held);
    return r;
}

/* Where the caret stands: in the page's text, or in Source in a link, in its text or its options;
 * *none where Source has none there, else *found where the page shows its text. */
static litryn_result caret_get(link_plan *p, litryn_live_text_place *place, bool *found, bool *none)
{
    *found = false;
    if (p->selected.visual)
    {
        const litryn_result r = litryn_live_caret_place(p->s, &p->proof, place);
        *found = r == LITRYN_OK;
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    const size_t body_at = litryn_authored_header_body(p->s->syntax, p->selected.source.start);
    const size_t at = body_at == SIZE_MAX ? p->selected.source.start : body_at;
    litryn_authored_origin body;
    TRY(link_at(p->s, document_authored(p->s), at, false, &body));
    *none = !body.length;
    if (*none)
    {
        return LITRYN_OK;
    }
    litryn_live_format_selection whole = p->selected;
    whole.source.start = body.start;
    whole.source.length = body.length;
    TRY(litryn_live_text_ready(p->s, p->selected));
    TRY(litryn_live_text_place_get(p->s, whole, place, found));
    place->start = place->end = at;
    return LITRYN_OK;
}

/* A new link at the caret, whose text is its target. */
static litryn_result target_put(link_plan *p)
{
    litryn_live_put_outcome put = {0};
    litryn_spelling link;
    litryn_spelling_init(&link, p->s->allocator);
    litryn_result r = litryn_spelling_add(&link, "\\link(");
    r = r == LITRYN_OK ? litryn_spelling_append(&link, p->written.bytes, p->written.length) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&link, "){") : r;
    for (size_t i = 0; r == LITRYN_OK && i < p->length; ++i)
    {
        const char c = p->target[i];
        r = c == '\\' || c == '{' || c == '}' ? litryn_spelling_append(&link, "\\", 1) : r;
        r = r == LITRYN_OK ? litryn_spelling_append(&link, &c, 1) : r;
    }
    r = r == LITRYN_OK ? litryn_spelling_add(&link, "}") : r;
    r = r == LITRYN_OK
            ? litryn_live_put_plan(p->s, p->selected, LITRYN_LIVE_INSERT_LINE, true, link.bytes,
                                   link.length, &p->edits, &p->bytes, &p->post, &put)
            : r;
    p->refused = r == LITRYN_OK && put.fits ? LITRYN_LIVE_EDIT_REFUSAL_NONE
                                            : LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE;
    p->made = true;
    litryn_spelling_destroy(&link);
    return r;
}

static litryn_result link_plan_make(link_plan *p)
{
    litryn_live_text_place place;
    const bool caret = p->selected.visual ? !p->proof.source.length : !p->selected.source.length;
    bool found;
    bool none = caret;
    TRY(caret ? caret_get(p, &place, &found, &none)
              : litryn_live_text_place_get(p->s, p->selected, &place, &found));
    p->refused = none ? LITRYN_LIVE_EDIT_REFUSAL_LINK_NONE : LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE;
    if (found)
    {
        litryn_format_text text;
        litryn_result r = litryn_live_text_read(p->s, &place, p->compact, &text);
        r = r == LITRYN_OK ? words_plan(p, &place, &text, &none) : r;
        litryn_format_text_destroy(&text);
        TRY(r);
    }
    return none && p->target ? target_put(p) : LITRYN_OK;
}

/* Whether text of its paragraph follows the page's selection. */
static bool text_follows(const native_selection *proof)
{
    const size_t i = litryn_live_selection_paragraph(proof, proof->last_target);
    if (i >= proof->view.paragraph_count)
    {
        return false;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&proof->view.records, i);
    return proof->logical + proof->logical_length < p.logical_start + p.logical_length;
}

/* The caret behind the new link that the planned source has, which its text ends in: on the page
 * only text of its paragraph has a place there, else it stays at the end of the link's own. */
static litryn_result behind_link(link_plan *p)
{
    const size_t end = p->post.start + p->post.length;
    const bool behind = !p->selected.visual || text_follows(&p->proof);
    litryn_authored_origin whole = {0};
    TRY(behind ? link_at(p->s, litryn_planned_revision_authored(p->s->planned), end, true, &whole)
               : LITRYN_OK);
    p->post.start = whole.length ? whole.start + whole.length : end;
    p->post.length = 0;
    p->post.start_affinity = p->post.end_affinity =
        whole.length ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    p->post.kind = p->post.end_kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    return LITRYN_OK;
}

static litryn_result link_commit(link_plan *p, litryn_live_update *out)
{
    litryn_live_session *const s = p->s;
    const litryn_source_edit *const edits = p->edits.data;
    bool admitted = false;
    if (p->edits.length > s->policy.edits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_live_planned_admits(s, NULL, edits, p->edits.length, &admitted));
    if (!admitted)
    {
        p->refused = LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE;
        return LITRYN_OK;
    }
    TRY(p->made ? behind_link(p) : LITRYN_OK);
    TRY(litryn_live_apply(s, s->state.epoch, s->state.revision, edits, p->edits.length, out));
    if (out->committed)
    {
        p->post.revision = s->state.revision;
        p->post = litryn_live_selection_kept(s, p->post);
    }
    return LITRYN_OK;
}

litryn_result litryn_live_link_edit(litryn_live_session *s, litryn_live_format_selection selected,
                                    const char *target, size_t length, bool compact,
                                    litryn_live_update *out,
                                    litryn_authored_edit_post_selection *post)
{
    if (!s || !out || !post)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_update){.revision = s->state.revision};
    *post = (litryn_authored_edit_post_selection){0};
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    link_plan p = {
        .s = s, .selected = selected, .compact = compact, .target = target, .length = length};
    litryn_spelling_init(&p.written, s->allocator);
    TRY(association(s, selected.target.epoch, selected.target.revision));
    TRY(selected.visual ? litryn_live_text_ready(s, selected) : litryn_live_frontend_prepare(s));
    TRY(selected.visual ? litryn_live_selection_get(s, selected.target, &p.proof) : LITRYN_OK);
    TRY(litryn_vector_init(&p.edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    TRY(litryn_vector_init(&p.bytes, s->allocator, 1, 1));
    litryn_result r = target ? target_write(&p) : LITRYN_OK;
    r = r == LITRYN_OK && !p.refused ? link_plan_make(&p) : r;
    r = r == LITRYN_OK && !p.refused && p.edits.length ? link_commit(&p, out) : r;
    if (r == LITRYN_OK && p.refused)
    {
        const litryn_authored_edit_selection at =
            selected.visual ? p.proof.source : selected.source;
        s->refusal = p.refused;
        s->refusal_start = at.start;
        s->refusal_length = at.length;
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *post = r == LITRYN_OK && out->committed ? p.post : *post;
    litryn_vector_destroy(&p.bytes);
    litryn_vector_destroy(&p.edits);
    litryn_spelling_destroy(&p.written);
    return r;
}
