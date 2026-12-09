#include "test_native_hit_answers.h"

/* An index made without its point and movement indexes refuses those queries until prepared; a
 * prepare refused at any allocation leaves it refusing them and answering the rest; prepared, it
 * answers as eager does. */
static int deferred_index(litryn_allocator a, const litryn_native_edit_descriptors *d,
                          litryn_native_edit_limits limits, const litryn_native_edit *eager,
                          litryn_inspection_identity id)
{
    litryn_native_edit_limits deferred = limits;
    deferred.without_points = deferred.without_movement = true;
    litryn_native_edit *lazy = NULL;
    CHECK(litryn_native_edit_create(a, d, deferred, &lazy) == LITRYN_OK);
    litryn_native_edit_hit h;
    CHECK(litryn_native_edit_move(lazy, id, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) != LITRYN_OK &&
          litryn_native_edit_frame_point(lazy, id, 0, SIZE_MAX, 0, 0, 0, &h) != LITRYN_OK);
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state fm = {0};
        litryn_native_edit *trial = NULL;
        CHECK(litryn_native_edit_create(test_allocator_make(&fm), d, deferred, &trial) ==
              LITRYN_OK);
        const size_t made = fm.attempts;
        fm.fail_on_attempt = made + fail;
        const litryn_result s = litryn_native_edit_prepare(trial, true, true);
        if (s == LITRYN_OK)
        {
            CHECK(!prepared_answers(eager, trial, id));
            litryn_native_edit_destroy(trial);
            CHECK(!fm.live_count && !fm.metadata_error);
            break;
        }
        CHECK(s == LITRYN_ERROR_OUT_OF_MEMORY);
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(trial, id, 0, &stop) == LITRYN_OK);
        CHECK(litryn_native_edit_prepare(trial, true, true) == LITRYN_OK);
        CHECK(!prepared_answers(eager, trial, id));
        litryn_native_edit_destroy(trial);
        CHECK(!fm.live_count && !fm.metadata_error);
    }
    /* Points alone, then movement: each builds only its own. */
    CHECK(litryn_native_edit_prepare(lazy, true, false) == LITRYN_OK);
    CHECK(litryn_native_edit_move(lazy, id, 0, LITRYN_NATIVE_EDIT_RIGHT, 0, &h) != LITRYN_OK);
    CHECK(litryn_native_edit_prepare(lazy, false, true) == LITRYN_OK &&
          litryn_native_edit_prepare(lazy, true, true) == LITRYN_OK);
    CHECK(!prepared_answers(eager, lazy, id));
    litryn_native_edit_destroy(lazy);
    return 0;
}
