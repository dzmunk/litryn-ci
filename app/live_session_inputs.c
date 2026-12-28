/* A visual command can take an ordered prefix of the waiting inputs.
 * The same proof supplies the transaction, its Undo cuts and its receipt. */
#include "cluster_parts.h"
#include "live_session_typed_formats.h"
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

static litryn_result edit(litryn_live_session *s, litryn_live_edit_target id,
                          litryn_live_edit_action action, const void *text, const void *source,
                          litryn_live_input_end end, litryn_live_paste *paste,
                          litryn_live_update *update)
{
    litryn_authored_edit_measurement work = {0};
    return end.source ? litryn_live_paste_source(s, id, text, end.text, source, end.source, paste,
                                                 update, &work)
                      : litryn_live_edit(s, id, action, text, end.text, update, &work);
}

static litryn_result try_text(litryn_live_session *s, litryn_live_edit_target id, const void *text,
                              size_t length, const void *source, size_t source_length,
                              size_t *supplied, litryn_live_typed_trial *out)
{
    *out = (litryn_live_typed_trial){.insertion = supplied != NULL};
    if (supplied)
    {
        if (length > SIZE_MAX - *supplied || source_length > SIZE_MAX - *supplied - length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        *supplied += length + source_length;
    }
    TRY(litryn_vector_init(&out->text, s->allocator, 1, 1));
    TRY(litryn_vector_init(&out->rounds, s->allocator, sizeof(litryn_live_typed_round),
                           _Alignof(litryn_live_typed_round)));
    TRY(litryn_vector_init(&out->changes, s->allocator, 1, 1));
    /* What an edit leaves in the session besides its commit, which this one has none of. */
    const litryn_live_chosen chosen = s->chosen;
    litryn_planned_revision *waiting = s->planned;
    s->planned = NULL;
    const size_t refused[] = {s->refusal_start, s->refusal_length};
    const litryn_live_edit_refusal refusal = s->refusal;
    const litryn_authored_edit_post_selection post = s->post;
    const litryn_authored_edit_post_selection before = s->before;
    const litryn_live_space_taken along = s->along;
    const bool breaking = s->breaking;
    const bool keying = s->keying;
    const bool parting = s->parting;
    const bool taking = s->taking;
    const bool limited = s->limited;
    const litryn_u64 operations = s->state.edit_operations;
    const litryn_u64 keep = s->keep;
    const litryn_live_typing_format *const typing = s->typing;
    const size_t typing_count = s->typing_count;
    const bool compact = s->typing_compact;
    litryn_live_update update;
    s->trying = out;
    litryn_live_paste paste = {0};
    const litryn_result r = edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, text, source,
                                 (litryn_live_input_end){length, source_length}, &paste, &update);
    if (r != LITRYN_OK || paste.reason)
    {
        out->planned = false;
    }
    s->trying = NULL;
    litryn_planned_revision_destroy(s->planned);
    s->planned = waiting;
    s->before = before;
    s->along = along;
    s->breaking = breaking;
    s->keying = keying;
    s->parting = parting;
    s->chosen = chosen;
    s->refusal_start = refused[0];
    s->refusal_length = refused[1];
    s->refusal = refusal;
    s->post = post;
    s->taking = taking;
    s->limited = limited;
    s->state.edit_operations = operations;
    litryn_live_typing_formats(s, keep, typing, typing_count, compact);
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

litryn_result litryn_live_typed_try(litryn_live_session *s, litryn_live_edit_target id,
                                    litryn_live_typed_trial *out)
{
    return try_text(s, id, "x", 1, NULL, 0, NULL, out);
}

void litryn_live_typed_trial_destroy(litryn_live_typed_trial *t)
{
    litryn_vector_destroy(&t->text);
    litryn_vector_destroy(&t->rounds);
    litryn_vector_destroy(&t->changes);
}

/* Both text and paragraph markers write single insertions. Their accepted
 * count and history boundaries come from the very bytes being staged. */
litryn_result litryn_live_insert_step(litryn_live_input_steps *steps, const void *bytes,
                                      size_t length)
{
    const size_t at = steps->spelling.length;
    if (!length || (at && steps->result.extra >= steps->offer->extra))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(&steps->spelling, bytes, length));
    if (at)
    {
        steps->cuts[steps->result.extra++] = at;
    }
    return LITRYN_OK;
}

/* Each text input must pass by itself. Retain the source spellings. The
 * final plan checks their joins once, before the journal reserves the steps. */
static litryn_result try_insertions(litryn_live_session *s, litryn_live_edit_target id,
                                    litryn_live_input_steps *out)
{
    const litryn_live_input *offer = out->offer;
    const unsigned extra = offer->extra;
    const litryn_live_input_end total = offer->total;
    const litryn_live_input_end *ends = offer->ends;
    const unsigned char *text = offer->text;
    const unsigned char *source = offer->source;
    litryn_live_input_end from = {0};
    for (unsigned i = 0; i <= extra; ++i)
    {
        const litryn_live_input_end to = i < extra ? ends[i] : total;
        if (to.text <= from.text || to.text > total.text || to.source > total.source ||
            (total.source && to.source <= from.source))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_live_typed_trial item;
        litryn_result r = try_text(s, id, text + from.text, to.text - from.text,
                                   source ? source + from.source : NULL, to.source - from.source,
                                   &out->result.trial_bytes, &item);
        if (!i)
        {
            out->start = item.at;
        }
        /* A hidden grapheme can bridge two stops without offering a stop
         * of its own. Only a visible ending may carry the next input. */
        const bool fits = item.planned && item.at == out->start &&
                          litryn_cluster_end_shows(item.text.data, item.text.length);
        if (r == LITRYN_OK && fits)
        {
            r = litryn_live_insert_step(out, item.text.data, item.text.length);
        }
        litryn_live_typed_trial_destroy(&item);
        if (r != LITRYN_OK || !fits)
        {
            return r;
        }
        from = to;
    }
    return LITRYN_OK;
}

/* The first input always retains the ordinary single-edit route, including
 * at a position where no further input can be proved. Never retry a commit. */
litryn_result litryn_live_apply_inputs(litryn_live_session *s, litryn_live_edit_target id,
                                       const litryn_live_input *input, litryn_live_paste *paste,
                                       litryn_live_update *update, litryn_live_input_result *out)
{
    *out = (litryn_live_input_result){0};
    if (!input->extra)
    {
        s->taking = input->taking;
        return edit(s, id, input->action, input->text, input->source, input->total, paste, update);
    }
    if (input->extra > LITRYN_LIVE_MAX_REPEATS || s->inputs || s->trying || s->typing_count ||
        input->taking || id.anchor != id.focus ||
        (input->ends && (!input->text || (input->total.source && !input->source))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    litryn_live_input_steps steps = {.offer = input};
    TRY(litryn_vector_init(&steps.spelling, s->allocator, 1, 1));
    /* For text we can plan the inputs at the supplied caret now. For keys,
     * the first edit must locate and prove the adjacent markers first. */
    litryn_result r = input->ends ? try_insertions(s, id, &steps) : LITRYN_OK;
    const bool planned = r == LITRYN_OK && (!input->ends || steps.result.extra);
    if (planned)
    {
        const litryn_live_input_end through = input->ends && steps.result.extra < input->extra
                                                  ? input->ends[steps.result.extra]
                                                  : input->total;
        s->inputs = &steps;
        r = edit(s, id, input->action, input->text, input->source, through, paste, update);
        s->inputs = NULL;
    }
    litryn_vector_destroy(&steps.spelling);
    out->trial_bytes = steps.result.trial_bytes;
    if (planned && update->committed)
    {
        *out = steps.result;
    }
    else if ((!planned || steps.result.extra) && (r == LITRYN_OK || r == LITRYN_ERROR_LIMIT ||
                                                  (planned && r == LITRYN_ERROR_INVALID_ARGUMENT)))
    {
        *paste = (litryn_live_paste){0};
        const litryn_live_input_end first = input->ends ? input->ends[0] : input->total;
        r = edit(s, id, input->action, input->text, input->source, first, paste, update);
    }
    return r;
}

litryn_result litryn_live_input_history(litryn_live_session *s, const litryn_source_edit *edits,
                                        size_t count, const size_t **cuts, size_t *cut_count)
{
    const litryn_live_input_steps *inputs = s->inputs;
    if (!inputs || !inputs->result.extra)
    {
        return LITRYN_OK;
    }
    if (count != 1 || edits->start != inputs->start || edits->delete_length != inputs->erased ||
        edits->insert_length != inputs->spelling.length ||
        (edits->insert_length &&
         memcmp(edits->insert, inputs->spelling.data, edits->insert_length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (inputs->erased)
    {
        return LITRYN_OK;
    }
    *cuts = inputs->cuts;
    *cut_count = inputs->result.extra;
    if (!inputs->offer->ends)
    {
        return LITRYN_OK; /* Blank markers have their own proof of ownership and placement. */
    }
    /* Removing the later inputs leaves the prefix in its original receiver.
     * Each last input was admitted with exactly the original following source.
     * No partial input, command or changed spelling can become an Undo state. */
    bool fits = false;
    TRY(litryn_live_planned_admits(s, NULL, edits, count, &fits));
    return fits && litryn_planned_revision_text_ends(s->planned, *cuts, *cut_count)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}
