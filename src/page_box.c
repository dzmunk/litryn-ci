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
