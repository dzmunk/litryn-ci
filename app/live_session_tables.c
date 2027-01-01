/* The table commands (EDITOR_APP "Tables from the page"): the change of the table a selection
 * stands in is planned (table_edit.h) and made in one transaction. */
#include "live_session_opened.h"
#include "live_session_text_formats.h"
#include "table_edit.h"
#include "table_read.h"

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

static const litryn_live_edit_refusal refusal_names[] = {
    [LITRYN_TABLE_DONE] = LITRYN_LIVE_EDIT_REFUSAL_NONE,
    [LITRYN_TABLE_NO_CELL] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_NO_CELL,
    [LITRYN_TABLE_ONE_CELL] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_ONE_CELL,
    [LITRYN_TABLE_ACROSS] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_ACROSS,
    [LITRYN_TABLE_PROBLEM] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_PROBLEM,
    [LITRYN_TABLE_NUMBER] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_NUMBER,
    [LITRYN_TABLE_COLUMNS] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_COLUMNS,
    [LITRYN_TABLE_LAST_ROW] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_ROW,
    [LITRYN_TABLE_LAST_COLUMN] = LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_COLUMN,
    [LITRYN_TABLE_UNTURNED] = LITRYN_LIVE_EDIT_REFUSAL_NONE, /* Its problem's code says it. */
};

/* Whether the table the selection's first paragraph stands in, a cell's or its caption, stands
 * whole (litryn_table_whole); *found false for none. */
static litryn_result selected_keeps(const native_selection *proof, litryn_table_keeps *out,
                                    bool *found)
{
    litryn_live_paragraphs_taken taken;
    TRY(litryn_live_paragraphs_taken_get(proof, &taken));
    const litryn_table *table =
        litryn_typography_table_of(
            proof->view.contexts, &(litryn_typography_cursor){0},
            litryn_text_paragraph_get(&proof->view.records, taken.first).context)
            .table;
    *found = table != NULL;
    *out = (litryn_table_keeps){.whole = !table || litryn_table_whole(table),
                                .otherwise = !table || table->together};
    return LITRYN_OK;
}

/* The selection's bytes of the source, in *at: the page's text there, whose table keeps as *keeps
 * says where *kept, or a range of Source, which waits for no page. */
static litryn_result selected_source(litryn_live_session *s, litryn_live_format_selection selected,
                                     litryn_authored_edit_selection *at, litryn_table_keeps *keeps,
                                     bool *kept)
{
    if (!selected.visual)
    {
        TRY(association(s, selected.target.epoch, selected.target.revision));
        *at = selected.source;
        return litryn_live_frontend_prepare(s);
    }
    native_selection proof;
    TRY(litryn_live_text_ready(s, selected));
    TRY(litryn_live_selection_get(s, selected.target, &proof));
    *at = proof.source;
    return selected_keeps(&proof, keeps, kept);
}

/* The planned change made, or its refusal named; *post what it leaves selected. */
static litryn_result change_done(litryn_live_session *s, const litryn_table_change *change,
                                 litryn_live_update *out, litryn_authored_edit_post_selection *post)
{
    bool admitted = change->refusal == LITRYN_TABLE_DONE;
    s->refusal = refusal_names[change->refusal];
    if (!admitted)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *post = (litryn_authored_edit_post_selection){
        .source_id = litryn_live_revision_now(s).id,
        .revision = s->state.revision,
        .start = change->start,
        .length = change->length,
        .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .end_affinity =
            change->length ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
    const litryn_vector *const edits = &change->made.edits;
    TRY(edits->length ? litryn_live_change_apply(s, NULL, edits->data, edits->length, false,
                                                 &admitted, out, post)
                      : LITRYN_OK);
    s->refusal = admitted ? LITRYN_LIVE_EDIT_REFUSAL_NONE : LITRYN_LIVE_EDIT_REFUSAL_TABLE_PROBLEM;
    return admitted ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_table_edit(litryn_live_session *s, litryn_live_format_selection selected,
                                     litryn_table_operation operation, bool compact,
                                     litryn_live_update *out,
                                     litryn_authored_edit_post_selection *post, unsigned *problem)
{
    if (!s || !out || !post || !problem)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *problem = 0;
    *out = (litryn_live_update){.revision = s->state.revision};
    *post = (litryn_authored_edit_post_selection){0};
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    litryn_authored_edit_selection at;
    litryn_table_keeps keeps;
    bool kept = false;
    TRY(selected_source(s, selected, &at, &keeps, &kept));
    const litryn_revision now = litryn_live_revision_now(s);
    litryn_table_change change;
    litryn_result r = litryn_table_edit(s->allocator, now.source, now.id, s->state.revision,
                                        now.syntax, now.authored, at.start, at.start + at.length,
                                        operation, kept ? &keeps : NULL, compact, &change);
    const bool beside = operation == LITRYN_TABLE_NEXT || operation == LITRYN_TABLE_PREVIOUS;
    if (r == LITRYN_OK && !(beside && change.refusal == LITRYN_TABLE_NO_CELL))
    {
        s->refusal_start = at.start;
        s->refusal_length = at.length;
        *problem = change.refusal == LITRYN_TABLE_UNTURNED
                       ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_CELL_TURN
                       : 0;
        r = change_done(s, &change, out, post);
    }
    litryn_table_change_destroy(&change);
    return r;
}

/* The turn all paragraphs of the selection have alike, 4 where they differ. */
static litryn_result shared_turn(const native_selection *proof, unsigned *out)
{
    litryn_typography_cursor contexts = {0};
    litryn_live_paragraphs_taken taken;
    TRY(litryn_live_paragraphs_taken_get(proof, &taken));
    *out = litryn_live_cell_turn(&proof->view, &contexts, taken.first);
    for (size_t i = taken.first; i <= taken.last && *out < 4;
         i = litryn_live_paragraphs_taken_next(&taken, i))
    {
        *out = litryn_live_cell_turn(&proof->view, &contexts, i) == *out ? *out : 4;
    }
    return LITRYN_OK;
}

litryn_result litryn_live_table_state_get(litryn_live_session *s, litryn_live_edit_target id,
                                          litryn_live_table_state *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_table_state){.found = false};
    native_selection proof;
    TRY(litryn_live_selection_get(s, id, &proof));
    size_t table;
    size_t rows = 0;
    TRY(litryn_table_round(s->source, s->state.revision, s->syntax, proof.source.start,
                           proof.source.start + proof.source.length, &table));
    if (table != LITRYN_SYNTAX_NONE)
    {
        TRY(litryn_table_count(s->source, s->state.revision, s->syntax, table, "header-rows",
                               &rows));
        litryn_table_keeps keeps;
        bool kept;
        TRY(selected_keeps(&proof, &keeps, &kept));
        *out = (litryn_live_table_state){.found = true, .headed = rows != 0, .whole = keeps.whole};
        return shared_turn(&proof, &out->turn);
    }
    return LITRYN_OK;
}
