/* What litryn_authored_reuse_changes states between two results, held against both of them node by
 * node and against their bytes. Included by test_authored_update.c. */

/* A result and the source it was made from. */
typedef struct read_result
{
    litryn_authored_result *result;
    unsigned char *bytes;
    size_t length;
} read_result;

static bool read_changes(const litryn_authored_result *was, litryn_authored_handle was_content,
                         const litryn_authored_result *now, litryn_authored_handle now_content,
                         litryn_authored_handle text, litryn_authored_changes *out)
{
    CHECK(litryn_authored_changes_init(out, litryn_allocator_system()) == LITRYN_OK);
    CHECK(litryn_authored_reuse_changes(was, was_content, now, now_content, text, out) ==
          LITRYN_OK);
    return true;
}

/* What changed in the whole document, and with its elements round `text`. */
static bool read_document_changes(const litryn_authored_result *was,
                                  const litryn_authored_result *now, litryn_authored_handle text,
                                  litryn_authored_changes *out)
{
    litryn_authored_handle a;
    litryn_authored_handle b;
    CHECK(litryn_authored_result_root_content(was, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_root_content(now, &b) == LITRYN_OK);
    CHECK(read_changes(was, a, now, b, text, out));
    return true;
}

/* The text an element holds. */
static bool text_of(const litryn_authored_result *r, litryn_authored_handle element,
                    litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    *out = litryn_authored_handle_null();
    CHECK(litryn_authored_result_node(r, element, &info) == LITRYN_OK);
    for (size_t i = 0; i < info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        CHECK(litryn_authored_result_entry(r, element, i, &entry) == LITRYN_OK);
        *out = entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ? entry.target : *out;
    }
    CHECK(litryn_authored_handle_is_valid(*out));
    return true;
}

/* Whether the place `was` between two bytes may be `now`: of an insertion there it may stand on
 * either side, and inside a range touched anywhere in what stands there now, ranges that meet
 * being stated as one. */
static bool may_stand(const litryn_vector *touched, size_t was, size_t now)
{
    const litryn_edit_range *t = touched->data;
    size_t moved = 0; /* Modular. */
    size_t i = 0;
    for (; i < touched->length && t[i].end < was; ++i)
    {
        moved += t[i].length - (t[i].end - t[i].start);
    }
    if (i == touched->length || t[i].start > was)
    {
        return now == was + moved;
    }
    if (t[i].start < was && was < t[i].end)
    {
        return t[i].start + moved <= now && now <= t[i].start + moved + t[i].length;
    }
    return now == was + moved + t[i].length - (t[i].end - t[i].start) ||
           (t[i].start == was && now == was + moved);
}

/* Whether bytes [start, end) of the source of one side lie in a range touched. */
static bool lies_in_touched(const litryn_vector *touched, bool before, size_t start, size_t end)
{
    const litryn_edit_range *t = touched->data;
    size_t moved = 0;
    for (size_t i = 0; i < touched->length; ++i)
    {
        const size_t low = t[i].start + (before ? 0 : moved);
        const size_t high = before ? t[i].end : low + t[i].length;
        if (low <= start && end <= high)
        {
            return true;
        }
        moved += t[i].length - (t[i].end - t[i].start);
    }
    return false;
}

static bool node_in_touched(const litryn_vector *touched, bool before,
                            const litryn_authored_result *r, litryn_authored_handle h)
{
    /* What is missing has no bytes, only the place to insert it at. */
    litryn_authored_origin own;
    return (litryn_authored_result_whole(r, h, &own) == LITRYN_OK ||
            litryn_authored_result_origin(r, h, 0, &own) == LITRYN_OK) &&
           lies_in_touched(touched, before, own.start, own.start + own.length);
}

/* Whether node `h` of `r` is touched where it begins. */
static bool begins_touched(const litryn_vector *touched, bool before,
                           const litryn_authored_result *r, litryn_authored_handle h)
{
    litryn_authored_origin own;
    return litryn_authored_result_whole(r, h, &own) == LITRYN_OK &&
           lies_in_touched(touched, before, own.start, own.start + 1);
}

/* Whether node `h` of `x` may be none of `y`, or another there: all of it is touched, or it is a
 * paragraph, a mark or a construct with its body, whose children another such has there, and is
 * touched where it begins. */
static bool may_differ(const litryn_vector *touched, bool before, const read_result *x,
                       const read_result *y, litryn_authored_handle h)
{
    litryn_authored_node_info info;
    return node_in_touched(touched, before, x->result, h) ||
           (litryn_authored_result_node(x->result, h, &info) == LITRYN_OK &&
            (info.kind == LITRYN_AUTHORED_PARAGRAPH || info.kind == LITRYN_AUTHORED_CONTENT ||
             info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
             litryn_authored_is_mark(info.kind)) &&
            begins_touched(touched, before, x->result, h) &&
            (litryn_authored_result_node(y->result, h, &info) != LITRYN_OK ||
             begins_touched(touched, !before, y->result, h)));
}

/* The next child of `h` from *at on that is none of those that may differ, null for none. */
static litryn_authored_handle next_kept(const litryn_vector *touched, bool before,
                                        const read_result *x, const read_result *y,
                                        litryn_authored_handle h, size_t *at)
{
    litryn_authored_handle child;
    while (litryn_authored_result_child(x->result, h, *at, &child) == LITRYN_OK)
    {
        if (!may_differ(touched, before, x, y, child))
        {
            return child;
        }
        ++*at;
    }
    return litryn_authored_handle_null();
}

static bool has_child(const litryn_authored_result *r, litryn_authored_handle h,
                      litryn_authored_handle child)
{
    litryn_authored_handle one;
    size_t i = 0;
    while (litryn_authored_result_child(r, h, i, &one) == LITRYN_OK && one.index != child.index)
    {
        ++i;
    }
    return litryn_authored_result_child(r, h, i, &one) == LITRYN_OK;
}

/* Whether a range touched ends at byte `from` or later, where node `h` of `r` begins at most, or
 * takes its first byte in. */
static bool begins_behind(const litryn_vector *touched, bool before,
                          const litryn_authored_result *r, litryn_authored_handle h, size_t from)
{
    litryn_authored_origin own;
    const litryn_edit_range *t = touched->data;
    size_t moved = 0;
    bool behind = false;
    CHECK(litryn_authored_result_whole(r, h, &own) == LITRYN_OK);
    for (size_t i = 0; !behind && i < touched->length; ++i)
    {
        const size_t end = before ? t[i].end : t[i].start + moved + t[i].length;
        behind = from <= end && end <= own.start + 1;
        moved += t[i].length - (t[i].end - t[i].start);
    }
    return behind;
}

/* The children of a node outside the ranges touched, one after another, and what its entries name
 * are the same in both but where those lie in them, and but for children that another node held or
 * holds: behind something touched that ended or began one more on one side, with children between
 * them of which the same is true, and something touched lies behind the last, before the next. */
static bool kept_children_equal(const read_result *was, const read_result *now,
                                litryn_authored_handle h, const litryn_vector *touched)
{
    const read_result *const side[2] = {was, now};
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    size_t at[2] = {0, 0};
    bool elsewhere = false; /* Whether the last child is one of those, */
    int last = 0;           /* of which side, */
    size_t past = 0;        /* and where it ends there. */
    CHECK(litryn_authored_result_node(was->result, h, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now->result, h, &b) == LITRYN_OK);
    while (true)
    {
        const litryn_authored_handle child[2] = {next_kept(touched, true, was, now, h, &at[0]),
                                                 next_kept(touched, false, now, was, h, &at[1])};
        const bool one = child[0].index == child[1].index;
        const int s =
            one ? last
                : !litryn_authored_handle_is_valid(child[0]) || has_child(now->result, h, child[0]);
        litryn_authored_origin own;
        litryn_authored_node_info held;
        if (one && !litryn_authored_handle_is_valid(child[0]))
        {
            break;
        }
        CHECK(one || (litryn_authored_handle_is_valid(child[s]) &&
                      !has_child(side[!s]->result, h, child[s]) &&
                      litryn_authored_result_node(side[!s]->result, child[s], &held) == LITRYN_OK));
        CHECK((one && !elsewhere) ||
              begins_behind(touched, s == 0, side[s]->result, child[s], one ? past : 0));
        CHECK(litryn_authored_result_whole(side[s]->result, child[s], &own) == LITRYN_OK);
        elsewhere = !one;
        last = s;
        past = own.start + own.length;
        at[0] += one || s == 0;
        at[1] += one || s == 1;
    }
    CHECK(a.entry_count == b.entry_count);
    for (size_t i = 0; i < a.entry_count; ++i)
    {
        litryn_authored_entry x;
        litryn_authored_entry y;
        CHECK(litryn_authored_result_entry(was->result, h, i, &x) == LITRYN_OK);
        CHECK(litryn_authored_result_entry(now->result, h, i, &y) == LITRYN_OK);
        /* A body joined or parted under a construct that stands is another where it lies. */
        CHECK(x.kind == y.kind && (x.target.index == y.target.index ||
                                   (node_in_touched(touched, true, was->result, x.target) &&
                                    node_in_touched(touched, false, now->result, y.target))));
    }
    return true;
}

/* Node `h` has the same issues in both, each where the bytes before it moved it. */
static bool issues_equal(const read_result *was, const read_result *now, litryn_authored_handle h,
                         const litryn_vector *touched)
{
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    CHECK(litryn_authored_result_node(was->result, h, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now->result, h, &b) == LITRYN_OK);
    CHECK(a.issue_count == b.issue_count);
    for (size_t i = 0; i < a.issue_count; ++i)
    {
        litryn_authored_issue x;
        litryn_authored_issue y;
        CHECK(litryn_authored_result_issue(was->result, h, i, &x) == LITRYN_OK);
        CHECK(litryn_authored_result_issue(now->result, h, i, &y) == LITRYN_OK);
        CHECK(x.domain == y.domain && x.code == y.code && x.has_origin == y.has_origin);
        CHECK(!x.has_origin || (may_stand(touched, x.origin.start, y.origin.start) &&
                                may_stand(touched, x.origin.start + x.origin.length,
                                          y.origin.start + y.origin.length)));
    }
    return true;
}

/* Every node outside the ranges touched is the same in both, but for one parted, joined or given
 * another name (may_differ): its kind and state, its issues, its children and entries, its own
 * bytes, and each of its origins where the bytes before it moved it. */
static bool rest_is_the_same(const read_result *was, const read_result *now,
                             const litryn_vector *touched)
{
    for (int back = 0; back < 2; ++back)
    {
        const read_result *x = back ? was : now;
        const read_result *y = back ? now : was;
        for (litryn_authored_handle h = litryn_authored_handle_null();
             litryn_authored_result_next_node(x->result, &h);)
        {
            litryn_authored_node_info a;
            litryn_authored_node_info b;
            CHECK(litryn_authored_result_node(x->result, h, &a) == LITRYN_OK);
            if (may_differ(touched, back != 0, x, y, h))
            {
                continue;
            }
            CHECK(litryn_authored_result_node(y->result, h, &b) == LITRYN_OK);
            /* Whether something in it has an issue or misses a part is a matter of what it holds,
             * and the document's own issues are its \document declarations'. */
            const litryn_u32 held =
                LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES | LITRYN_AUTHORED_NODE_INCOMPLETE |
                (a.kind == LITRYN_AUTHORED_DOCUMENT
                     ? LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_HAS_ISSUES
                     : 0);
            CHECK(((a.flags ^ b.flags) & ~held) == 0);
            CHECK(a.kind == b.kind && a.origin_count == b.origin_count);
            if (!back)
            {
                continue;
            }
            CHECK(kept_children_equal(was, now, h, touched));
            CHECK(a.kind == LITRYN_AUTHORED_DOCUMENT || issues_equal(was, now, h, touched));
            const bool leaf = a.kind != LITRYN_AUTHORED_CONTENT &&
                              a.child_count + a.entry_count + b.child_count + b.entry_count == 0;
            for (size_t i = 0; i < a.origin_count; ++i)
            {
                litryn_authored_origin o;
                litryn_authored_origin p;
                CHECK(litryn_authored_result_origin(was->result, h, i, &o) == LITRYN_OK);
                CHECK(litryn_authored_result_origin(now->result, h, i, &p) == LITRYN_OK);
                CHECK(o.role == p.role && o.occurrence == p.occurrence);
                CHECK(may_stand(touched, o.start, p.start) &&
                      may_stand(touched, o.start + o.length, p.start + p.length));
                /* What holds others says the bytes between them, not theirs. */
                const bool round = !leaf && (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE ||
                                             o.role == LITRYN_AUTHORED_ORIGIN_BODY ||
                                             o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT ||
                                             o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ||
                                             o.role == LITRYN_AUTHORED_ORIGIN_CONTENT_ARGUMENT);
                CHECK(round || (o.length == p.length &&
                                memcmp(was->bytes + o.start, now->bytes + p.start, o.length) == 0));
            }
        }
    }
    return true;
}

/* The children stated: in order and apart, each replacing one and making one unless a side has
 * none; every other child one of both. Those whose bytes meet hold the ranges touched between
 * them, from the first one's start to the last one's end. */
static bool children_are_stated(const read_result *was, litryn_authored_handle was_content,
                                const read_result *now, litryn_authored_handle now_content,
                                const litryn_authored_changes *s)
{
    const litryn_authored_child_change *c = s->children.data;
    const litryn_edit_range *t = s->touched.data;
    litryn_authored_node_info a;
    litryn_authored_node_info b;
    CHECK(litryn_authored_result_node(was->result, was_content, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_node(now->result, now_content, &b) == LITRYN_OK);
    size_t i = 0;
    size_t j = 0;
    size_t range = 0;
    size_t start = 0; /* Of the changes that meet, and what they grow by, modular. */
    size_t grown = 0;
    for (size_t k = 0; k <= s->children.length; ++k)
    {
        const size_t stop = k < s->children.length ? c[k].first : a.child_count;
        CHECK(stop >= i);
        for (; i < stop; ++i, ++j)
        {
            litryn_authored_handle x;
            litryn_authored_handle y;
            CHECK(litryn_authored_result_child(was->result, was_content, i, &x) == LITRYN_OK);
            CHECK(litryn_authored_result_child(now->result, now_content, j, &y) == LITRYN_OK);
            CHECK(x.index == y.index && !node_in_touched(&s->touched, true, was->result, x));
        }
        if (k == s->children.length)
        {
            break;
        }
        CHECK((c[k].was != 0 && c[k].made != 0) || a.child_count == 0 || b.child_count == 0);
        CHECK(c[k].was <= a.child_count - i && c[k].made <= b.child_count - j);
        CHECK(k == 0 || c[k - 1].end <= c[k].start);
        start = k != 0 && c[k - 1].end == c[k].start ? start : c[k].start;
        grown += c[k].length - (c[k].end - c[k].start);
        i += c[k].was;
        j += c[k].made;
        if (k + 1 < s->children.length && c[k + 1].start == c[k].end)
        {
            continue;
        }
        const size_t first = range;
        for (; range < s->touched.length && t[range].end <= c[k].end; ++range)
        {
            grown -= t[range].length - (t[range].end - t[range].start);
        }
        CHECK(range != first && t[first].start == start && t[range - 1].end == c[k].end);
        CHECK(grown == 0);
    }
    CHECK(j == b.child_count && range == s->touched.length);
    return true;
}

/* All the reader states between two results of one initialization, for the document and for every
 * `stride`th Content node both have; and how many bytes it touches. */
static bool changes_hold(const read_result *was, const read_result *now,
                         litryn_authored_handle round, size_t stride, size_t *out_bytes)
{
    litryn_authored_handle a;
    litryn_authored_handle b;
    litryn_authored_changes all;
    size_t grown = 0;
    CHECK(litryn_authored_result_root_content(was->result, &a) == LITRYN_OK);
    CHECK(litryn_authored_result_root_content(now->result, &b) == LITRYN_OK);
    CHECK(read_changes(was->result, a, now->result, b, round, &all) && all.stated);
    *out_bytes = 0;
    for (size_t i = 0; i < all.touched.length; ++i)
    {
        const litryn_edit_range *t = (const litryn_edit_range *)all.touched.data + i;
        CHECK(t->start <= t->end && t->end <= was->length && (i == 0 || t[-1].end < t->start));
        grown += t->length - (t->end - t->start);
        *out_bytes += t->length;
    }
    CHECK(was->length + grown == now->length);
    CHECK(children_are_stated(was, a, now, b, &all));
    CHECK(rest_is_the_same(was, now, &all.touched));
    size_t seen = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(was->result, &h);)
    {
        litryn_authored_node_info x;
        litryn_authored_node_info y;
        CHECK(litryn_authored_result_node(was->result, h, &x) == LITRYN_OK);
        if (x.kind != LITRYN_AUTHORED_CONTENT || h.index == a.index ||
            litryn_authored_result_node(now->result, h, &y) != LITRYN_OK ||
            y.kind != LITRYN_AUTHORED_CONTENT || seen++ % stride != 0)
        {
            continue;
        }
        litryn_authored_changes text;
        CHECK(read_changes(was->result, h, now->result, h, round, &text) && text.stated);
        CHECK(children_are_stated(was, h, now, h, &text));
        for (size_t i = 0; i < text.touched.length; ++i)
        {
            const litryn_edit_range *t = (const litryn_edit_range *)text.touched.data + i;
            CHECK(lies_in_touched(&all.touched, true, t->start, t->end));
        }
        litryn_authored_changes_destroy(&text);
    }
    litryn_authored_changes_destroy(&all);
    return true;
}

/* Results that share no storage, or not their handles: nothing is stated. */
static bool changes_unstated(const read_result *was, const read_result *now)
{
    litryn_authored_changes all;
    CHECK(read_document_changes(was->result, now->result, litryn_authored_handle_null(), &all));
    CHECK(!all.stated && all.children.length == 0 && all.touched.length == 0);
    litryn_authored_changes_destroy(&all);
    return true;
}
