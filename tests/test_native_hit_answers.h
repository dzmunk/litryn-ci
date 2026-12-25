#ifndef LITRYN_TEST_NATIVE_HIT_ANSWERS_H
#define LITRYN_TEST_NATIVE_HIT_ANSWERS_H

/* Indexes built when first asked (litryn_native_edit_prepare) answer exactly as those built at
 * construction: every stop's arrow and word moves and a grid of points on every page and target,
 * compared field by field with an index made with them. */
static bool same_hit(litryn_result ra, const litryn_native_edit_hit *a, litryn_result rb,
                     const litryn_native_edit_hit *b)
{
    if (ra != rb)
    {
        return false;
    }
    if (ra != LITRYN_OK)
    {
        return true;
    }
    const litryn_native_edit_stop *x = &a->stop;
    const litryn_native_edit_stop *y = &b->stop;
    return a->outcome == b->outcome && a->visits == b->visits &&
           (a->outcome == LITRYN_NATIVE_EDIT_NONE ||
            (x->target == y->target && x->page == y->page && x->line == y->line &&
             x->cluster == y->cluster && x->logical == y->logical && x->id == y->id &&
             x->x == y->x && x->top == y->top && x->bottom == y->bottom && x->after == y->after));
}

/* 1 when an answer of lazy differs from eager's; 0 when all are equal. */
static int prepared_answers(const litryn_native_edit *eager, const litryn_native_edit *lazy,
                            litryn_inspection_identity id)
{
    litryn_native_edit_view view;
    CHECK(litryn_native_edit_get(eager, &view) == LITRYN_OK);
    for (size_t stop = 0; stop < 2 * view.count; ++stop)
    {
        /* Not every edge is a stop: one that is not still has its (refused) moves compared. */
        litryn_native_edit_stop at = {0};
        const bool real = litryn_native_edit_stop_get(eager, id, stop, &at) == LITRYN_OK;
        for (unsigned direction = 0; direction <= LITRYN_NATIVE_EDIT_DOWN; ++direction)
        {
            const litryn_i64 preferred[] = {0, at.x};
            for (size_t p = 0; p < (real ? 2u : 1u); ++p)
            {
                litryn_native_edit_hit a = {0};
                litryn_native_edit_hit b = {0};
                const litryn_result ra = litryn_native_edit_move(
                    eager, id, stop, (litryn_native_edit_direction)direction, preferred[p], &a);
                const litryn_result rb = litryn_native_edit_move(
                    lazy, id, stop, (litryn_native_edit_direction)direction, preferred[p], &b);
                CHECK(same_hit(ra, &a, rb, &b));
            }
        }
        for (unsigned direction = 0; direction <= LITRYN_NATIVE_EDIT_WORD_FORWARD; ++direction)
        {
            litryn_native_edit_hit a = {0};
            litryn_native_edit_hit b = {0};
            const litryn_result ra = litryn_native_edit_word_move(
                eager, id, stop, (litryn_native_edit_word_direction)direction, &a);
            const litryn_result rb = litryn_native_edit_word_move(
                lazy, id, stop, (litryn_native_edit_word_direction)direction, &b);
            CHECK(same_hit(ra, &a, rb, &b));
        }
    }
    for (size_t page = 0; page < view.pages; ++page)
    {
        const litryn_page_box *box = &view.page_boxes[page];
        for (size_t target = 0; target < view.targets; ++target)
        {
            for (int i = -1; i <= 8; ++i)
            {
                for (int j = -1; j <= 8; ++j)
                {
                    const litryn_i64 x =
                        box->body_left + (box->body_right - box->body_left) / 8 * (litryn_i64)i;
                    const litryn_i64 y =
                        box->body_top + (box->body_bottom - box->body_top) / 8 * (litryn_i64)j;
                    litryn_native_edit_hit a = {0};
                    litryn_native_edit_hit b = {0};
                    const litryn_result ra =
                        litryn_native_edit_frame_point(eager, id, target, SIZE_MAX, page, x, y, &a);
                    const litryn_result rb =
                        litryn_native_edit_frame_point(lazy, id, target, SIZE_MAX, page, x, y, &b);
                    CHECK(same_hit(ra, &a, rb, &b));
                }
            }
        }
    }
    CHECK(litryn_native_edit_navigation_storage(eager) ==
              litryn_native_edit_navigation_storage(lazy) &&
          litryn_native_edit_navigation_records(eager) ==
              litryn_native_edit_navigation_records(lazy) &&
          litryn_native_edit_word_storage(eager) == litryn_native_edit_word_storage(lazy) &&
          litryn_native_edit_word_records(eager) == litryn_native_edit_word_records(lazy));
    return 0;
}
#endif
