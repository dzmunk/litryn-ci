/* The ordered geometry a retained publication reads, beside what its evaluations do. Each range
 * names its length and the exact records that repeat, with physical bases on the first frame. */
#include "native_publication_internal.h"
#include "story_key_words.h"
#include <stdint.h>

/* One page as a layout reads it: its side, its size and its margins. What lies beyond its trim no
 * text reads. */
static litryn_result page_key(const litryn_publishing_page *page, litryn_vector *key)
{
    const litryn_publishing_paper *paper = page->paper;
    TRY(key_word(key, page->side));
    TRY(key_length(key, paper->width));
    TRY(key_length(key, paper->height));
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(key_length(key, paper->margins[k]));
    }
    return LITRYN_OK;
}

/* The pages a text stands on: of each row of them alike, how many it has and those that repeat. */
static litryn_result pages_key(const litryn_publishing *model, const litryn_text_stand *stand,
                               litryn_vector *key)
{
    const litryn_text_runs *pages = &stand->pages;
    const litryn_text_run *runs = litryn_text_runs_rows(pages);
    TRY(key_word(key, pages->count));
    for (size_t i = 0; i < pages->run_count; ++i)
    {
        const size_t end = runs[i].first + runs[i].count;
        for (size_t page = runs[i].first; page < end;)
        {
            const litryn_publishing_page *first = litryn_publishing_page_definition_at(model, page);
            if (!first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t past = first->run.first + first->run.count;
            const size_t count = (past < end ? past : end) - page;
            const size_t period = first->run.period < count ? first->run.period : count;
            TRY(key_word(key, count));
            TRY(key_word(key, period));
            for (size_t k = 0; k < period; ++k)
            {
                TRY(page_key(litryn_publishing_page_definition_at(model, page + k), key));
            }
            page += count;
        }
    }
    return LITRYN_OK;
}

static litryn_result frame_key(const litryn_publishing *model, const litryn_publishing_view *graph,
                               size_t at, const litryn_text_stand *stand, litryn_vector *key)
{
    const litryn_publishing_frame_view f_position = litryn_publishing_frame_at(graph->order, at);
    const litryn_publishing_frame *f = f_position.definition;
    TRY(key_word(key, litryn_text_stand_own_frame(stand, at).own));
    TRY(key_word(key, litryn_text_stand_own(stand, f_position.page).own));
    TRY(key_word(key, f_position.occurrence));
    TRY(key_word(key, f->columns));
    TRY(key_word(key, f->column_balance));
    TRY(key_word(key, f->vertical_align)); /* Its lines' place. */
    TRY(key_word(key, f->first_baseline));
    TRY(key_length(key, f->first_baseline_length));
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        TRY(key_length(key, f->lengths[i]));
    }
    /* A shaped frame's outline: its segments and bounds; a path
     * frame's reach, side, alignment and effect too. */
    TRY(key_word(key, f->shaped));
    TRY(key_word(key, f->along));
    if (f->along)
    {
        TRY(key_word(key, f->path_bottom));
        TRY(key_word(key, f->path_align));
        TRY(key_word(key, f->path_effect));
        TRY(key_word(key, (litryn_u64)f->along_start));
        TRY(key_word(key, (litryn_u64)f->along_end));
        TRY(key_word(key, (litryn_u64)f->along_length));
    }
    if (f->shaped && f->shape < graph->shape_count)
    {
        const litryn_publishing_shape *outline = &graph->shapes[f->shape];
        TRY(key_word(key, outline->segment_count));
        for (size_t k = 0; k < outline->segment_count; ++k)
        {
            const litryn_path_segment *g = &graph->path_segments[outline->segments + k];
            TRY(key_word(key, g->verb));
            for (size_t j = 0; j < 3; ++j)
            {
                TRY(key_word(key, (litryn_u64)g->x[j]));
                TRY(key_word(key, (litryn_u64)g->y[j]));
            }
        }
        for (size_t j = 0; j < 4; ++j)
        {
            TRY(key_word(key, (litryn_u64)f->shape_box[j]));
        }
    }
    /* The text wraps reaching its columns: a shape moved on its page
     * recomposes the stories it wraps. */
    for (size_t column = 0; column < f->columns; ++column)
    {
        /* Every one, however many: up to 16 read in place, as most columns are, more
         * counted and then read whole. */
        litryn_publishing_wrap_block small[16];
        litryn_publishing_wrap_block *blocks = small;
        size_t count = 0;
        if (graph->wrap_sources.blocks)
        {
            TRY(litryn_publishing_wraps(model, at, column, small, sizeof(small) / sizeof(*small),
                                        &count));
        }
        TRY(key_word(key, count));
        litryn_result read = LITRYN_OK;
        if (count > sizeof(small) / sizeof(*small))
        {
            if (count > SIZE_MAX / sizeof(*blocks))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            blocks = NULL;
            read = litryn_allocate(key->allocator, count * sizeof(*blocks),
                                   _Alignof(litryn_publishing_wrap_block), (void **)&blocks);
            size_t written = 0;
            read = read == LITRYN_OK
                       ? litryn_publishing_wraps(model, at, column, blocks, count, &written)
                       : read;
            read = read == LITRYN_OK && written != count ? LITRYN_ERROR_INVALID_ARGUMENT : read;
        }
        for (size_t k = 0; read == LITRYN_OK && k < count; ++k)
        {
            read = key_word(key, (litryn_u64)blocks[k].top);
            read = read == LITRYN_OK ? key_word(key, (litryn_u64)blocks[k].bottom) : read;
            read = read == LITRYN_OK ? key_word(key, (litryn_u64)blocks[k].left) : read;
            read = read == LITRYN_OK ? key_word(key, (litryn_u64)blocks[k].right) : read;
            read = read == LITRYN_OK ? key_word(key, blocks[k].column) : read;
        }
        if (blocks && blocks != small)
        {
            litryn_deallocate(key->allocator, blocks, count * sizeof(*blocks),
                              _Alignof(litryn_publishing_wrap_block));
        }
        TRY(read);
        /* Its outline wraps: their rings in the frame's coordinates, gaps and sides. */
        if (!graph->wrap_sources.outlines)
        {
            TRY(key_word(key, 0));
            continue;
        }
        litryn_vector rings;
        litryn_vector outlines;
        TRY(litryn_vector_init(&rings, key->allocator, sizeof(litryn_path_segment),
                               _Alignof(litryn_path_segment)));
        litryn_result r =
            litryn_vector_init(&outlines, key->allocator, sizeof(litryn_publishing_wrap_outline),
                               _Alignof(litryn_publishing_wrap_outline));
        r = r == LITRYN_OK ? litryn_publishing_wrap_outlines(model, at, column, &rings, &outlines)
                           : r;
        r = r == LITRYN_OK ? key_word(key, outlines.length) : r;
        const litryn_publishing_wrap_outline *o = outlines.data;
        for (size_t k = 0; r == LITRYN_OK && k < outlines.length; ++k)
        {
            r = key_word(key, o[k].keep);
            for (size_t g = 0; r == LITRYN_OK && g < 4; ++g)
            {
                r = key_word(key, (litryn_u64)o[k].gap[g]);
            }
            r = r == LITRYN_OK ? key_word(key, o[k].count) : r;
        }
        const litryn_path_segment *seg = rings.data;
        for (size_t k = 0; r == LITRYN_OK && k < rings.length; ++k)
        {
            r = key_word(key, (litryn_u64)seg[k].verb);
            r = r == LITRYN_OK ? key_word(key, (litryn_u64)seg[k].x[0]) : r;
            r = r == LITRYN_OK ? key_word(key, (litryn_u64)seg[k].y[0]) : r;
        }
        litryn_vector_destroy(&rings);
        litryn_vector_destroy(&outlines);
        TRY(r);
    }
    return LITRYN_OK;
}

static litryn_result frames_key(const litryn_publishing *model, const litryn_publishing_view *graph,
                                size_t story, const litryn_text_stand *stand, litryn_vector *key)
{
    /* The size of the publication's first page is the measure of a line no frame has room for. */
    const litryn_publishing_page *cover = litryn_publishing_page_definition_at(model, 0);
    TRY(cover ? key_length(key, cover->paper->width) : LITRYN_OK);
    TRY(cover ? key_length(key, cover->paper->height) : LITRYN_OK);
    TRY(pages_key(model, stand, key));
    size_t boundary = 0;
    for (size_t at = litryn_publishing_story_at(graph->order, story).first_frame; at != SIZE_MAX;)
    {
        if (at >= graph->frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_frame_view f_position =
            litryn_publishing_frame_at(graph->order, at);
        const litryn_publishing_frame *f = f_position.definition;
        litryn_publishing_geometry_range range = {.count = 1, .period = 1};
        if (f->generated)
        {
            range = litryn_publishing_geometry_at(model, LITRYN_PUBLISHING_BODY_GEOMETRY,
                                                  f_position.page, &boundary);
            if (!range.period || range.count > graph->frame_count - at)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        TRY(key_word(key, range.count));
        TRY(key_word(key, range.period));
        for (size_t i = 0; i < range.period; ++i)
        {
            TRY(frame_key(model, graph, at + i, stand, key));
        }
        at = litryn_publishing_frame_at(graph->order, at + range.count - 1).next;
    }
    /* The text's own objects that stand where the graph says (litryn_publishing_anchor_wrap), as
     * its layout reads them. */
    size_t fixed = 0;
    for (size_t k = 0; k < graph->anchor_wrap_count; ++k)
    {
        const litryn_publishing_anchor_wrap *w = &graph->anchor_wraps[k];
        if (w->story != story || w->frame >= graph->frame_count)
        {
            continue;
        }
        const litryn_u64 words[] = {w->paragraph,
                                    w->at,
                                    litryn_text_stand_own_frame(stand, w->frame).own,
                                    litryn_text_stand_own(stand, w->page).own,
                                    w->column,
                                    (litryn_u64)w->box[0],
                                    (litryn_u64)w->box[1],
                                    (litryn_u64)w->box[2],
                                    (litryn_u64)w->box[3],
                                    w->pile,
                                    (litryn_u64)w->reach,
                                    w->group,
                                    w->floor};
        for (size_t i = 0; i < sizeof(words) / sizeof(*words); ++i)
        {
            TRY(key_word(key, words[i]));
        }
        ++fixed;
    }
    return key_word(key, fixed);
}

/* Which copy of a repeated text this is and what it asks of its page are none of its inputs
 * (litryn_copies). */
litryn_result litryn_native_publication_story_key(const litryn_native_publication_request *q,
                                                  const litryn_publishing_view *graph, size_t story,
                                                  const litryn_text_stand *stand,
                                                  litryn_allocator allocator, litryn_story_key *out)
{
    const litryn_publishing_copy copy = litryn_publishing_story_at(graph->order, story).copy;
    TRY(litryn_story_key_make(allocator, &q->document, graph, story, out));
    TRY(key_word(&out->words, copy.text ? SIZE_MAX : story));
    return frames_key(q->document.document.publishing, graph, story, stand, &out->words);
}
