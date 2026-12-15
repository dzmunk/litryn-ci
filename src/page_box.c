#include "page_box.h"

bool litryn_page_box_valid(litryn_page_box p)
{
    if (p.paper_width <= 0 || p.paper_height <= 0 || p.body_left < 0 || p.body_top < 0 ||
        p.body_left >= p.body_right || p.body_top >= p.body_bottom ||
        p.body_right > p.paper_width || p.body_bottom > p.paper_height ||
        p.consumed_flow_extent <= 0 || (p.blank && p.overfull))
    {
        return false;
    }
    if (!p.source_page)
    {
        return p.body_left == 0 && p.body_top == 0 && p.body_right == p.paper_width &&
               p.body_bottom == p.paper_height && p.consumed_flow_extent == p.paper_height;
    }
    return p.overfull == (p.consumed_flow_extent > p.body_bottom - p.body_top);
}

bool litryn_page_box_equal(litryn_page_box a, litryn_page_box b)
{
    return a.paper_width == b.paper_width && a.paper_height == b.paper_height &&
           a.body_left == b.body_left && a.body_top == b.body_top && a.body_right == b.body_right &&
           a.body_bottom == b.body_bottom && a.consumed_flow_extent == b.consumed_flow_extent &&
           a.source_page == b.source_page && a.blank == b.blank && a.overfull == b.overfull;
}

/* Uniform prose pages share a policy; explicit frame publications instead
 * carry independently validated page and line-column boxes. */
bool litryn_page_box_same_layout(litryn_page_box a, litryn_page_box b)
{
    return a.source_page == b.source_page &&
           (!a.source_page || (a.paper_width == b.paper_width && a.paper_height == b.paper_height &&
                               a.body_left == b.body_left && a.body_top == b.body_top &&
                               a.body_right == b.body_right && a.body_bottom == b.body_bottom));
}

bool litryn_line_box_equal(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.order == b.order && a.frame == b.frame;
}

bool litryn_line_boxes_valid(const litryn_line_box *b, size_t count, const litryn_page_box *pages,
                             size_t page_count, size_t *scratch)
{
    if ((count && (!b || !scratch)) || (page_count && !pages))
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        scratch[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (b[i].left >= b[i].right || b[i].top >= b[i].bottom || b[i].page >= page_count ||
            pages[b[i].page].blank || b[i].order >= count || scratch[b[i].order] != SIZE_MAX ||
            (i && b[i].page < b[i - 1].page))
        {
            return false;
        }
        scratch[b[i].order] = i;
    }
    return true;
}
