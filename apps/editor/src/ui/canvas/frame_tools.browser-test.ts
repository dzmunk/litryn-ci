// The handles standing in while a publication's graph is read (frame_tools.ts `installStandIns`):
// on a page that stands as the graph drew it, the page's objects keep their handles, the elements
// drawn before with the keyboard where it was, for an installation never kept, where a press waits
// for the next; on a page drawn anew none, since only the unread graph places them there.
import { assert, test } from '../../testing/browser_harness';
import { canvas, handle, page } from '../../testing/canvas_pages';

test("standing in, a page that stands keeps its objects' handles, the keyboard with them, and a page drawn anew has none", (root) => {
    const c = canvas(root);
    const [first, second] = c.pages as [SVGSVGElement, SVGSVGElement];
    c.draw(c.pages);
    const lead = handle(first, 'lead')!;
    assert.ok(lead && handle(second, 'continued'), "the graph's installation draws both");
    lead.focus();
    assert.equal(document.activeElement, lead, 'lead has the keyboard');
    // The quiet completion paints the second page anew; its graph is still read.
    const fresh = page(root);
    second.replaceWith(fresh);
    c.draw([first, fresh], new Set([first]));
    assert.equal(handle(first, 'lead'), lead, "lead's handle is the one drawn before");
    assert.equal(document.activeElement, lead, 'with the keyboard');
    assert.equal(lead.getAttribute('tabindex'), '0', 'still one the keyboard reaches');
    assert.equal(handle(fresh, 'continued'), null, 'none on the page drawn anew');
    // The installation of the graph read draws both again, lead's still the same.
    c.draw([first, fresh]);
    assert.equal(handle(first, 'lead'), lead, 'kept by the installation that follows');
    assert.ok(handle(fresh, 'continued'), 'and the new page has its handle');
});

test("standing in where a page was added before them, no page stands: none of the page's objects has a handle", (root) => {
    const c = canvas(root);
    const [first, second] = c.pages as [SVGSVGElement, SVGSVGElement];
    c.draw(c.pages);
    const before = page(root);
    first.before(before);
    // Each page stands at another index than the graph names: none stands.
    c.draw([before, first, second], new Set());
    assert.equal(root.querySelectorAll('[data-publishing-object]').length, 0, 'no handle drawn');
});
