typedef struct score_policy_fault
{
    size_t calls, fail_at;
} score_policy_fault;

static litryn_result score_fault_fitting(void *user, const litryn_fitting_intrinsic_request *q,
                                         litryn_fitting_intrinsic_certificate *out)
{
    score_policy_fault *fault = user;
    if (++fault->calls == fault->fail_at)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    return guarded_intrinsic(NULL, q, out);
}

static bool candidate_policy_failures(void)
{
    setup s = {0};
    backend b = {.concat = true};
    spacing p = {.stretch = 20, .shrink = 5};
    language language_policy = {0};
    CHECK(prepare(&s, "aa bb. cc dd ee ff", 0, &b, LITRYN_TYPESETTING_AUTO));
    litryn_hyphenation_result *h = NULL;
    CHECK(hyphenate(&s, &language_policy, &h));
    litryn_paragraph_optimizer_request q = request(&s, h, &b, &p, 45);
    q.fitting = guarded_fitting;
    q.selection = LITRYN_PARAGRAPH_SELECTION_FIT_FIRST;
    score_policy_fault fault = {0};
    litryn_paragraph_interactive_options options = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .fitting_intrinsic = score_fault_fitting,
                                                    .fitting_intrinsic_user = &fault};
    litryn_paragraph_optimizer_report r;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &options,
                                                       &r) == LITRYN_OK &&
          r.result);
    size_t calls = fault.calls;
    CHECK(calls > r.work.replay_lines);
    litryn_paragraph_optimizer_destroy(r.result);
    /* Every required candidate callback, including losing candidates, must propagate failure. */
    for (size_t at = 1; at <= calls; ++at)
    {
        fault = (score_policy_fault){.fail_at = at};
        litryn_paragraph_optimizer_report sentinel;
        memset(&sentinel, 0xa5, sizeof(sentinel));
        r = sentinel;
        test_allocator_state a = {0};
        CHECK(litryn_paragraph_optimizer_build_interactive(test_allocator_make(&a), &q, &options,
                                                           &r) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(fault.calls == at && !a.live_count && !a.metadata_error &&
              !memcmp(&r, &sentinel, sizeof(r)));
    }
    litryn_hyphenation_destroy(h);
    cleanup(&s);
    return true;
}
