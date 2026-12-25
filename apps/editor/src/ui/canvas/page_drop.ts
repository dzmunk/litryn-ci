// A page's object dragged onto another page (EDITOR_APP "Objects stay on their page"): over a page
// written in source that it can go to (page_carry.ts `staysOnPage`), its outline is drawn there,
// where the drop puts it, and the release carries it there; over one it cannot go to it stays on
// its own page. The page under the pointer is the one whose box holds it, as the press read the
// boxes (page_places.ts).
import type { Extent } from '../../edits/on_page';
import type { Gestures, Installation } from './installation';
import { setAttributes } from './svg';
import { placesOf } from './page_places';

/** The index among the installation's pages of a page other than `own` whose box holds the point
 * `at`, or -1: with one page, none is looked for. */
export function otherPageUnder(
    { inst, gestures }: { inst: Installation; gestures: Gestures },
    own: number,
    at: { clientX: number; clientY: number },
) {
    if (inst.pages.length < 2) return -1;
    const page = placesOf(gestures).under(inst, at);
    return page === own ? -1 : page;
}

/** The outline, in `stroke`, an object carried onto another page shows there: drawn at `box` on
 * page `page` (its index), or taken away (`page` -1). It ends with the installation. */
export function carriedOutline(inst: Installation, stroke: string) {
    let shown: SVGGElement | null = null;
    return (page: number, box?: Extent) => {
        const target = inst.pages[page];
        if (!target || !box) {
            shown?.remove();
            shown = null;
            return;
        }
        if (shown?.ownerSVGElement !== target) {
            shown?.remove();
            shown = inst.svg('g');
            shown.dataset.publishingCarried = '';
            const rect = inst.svg('rect');
            setAttributes(rect, {
                fill: 'none',
                stroke,
                'stroke-width': '0.015625',
                'stroke-dasharray': '.06 .03',
                'pointer-events': 'none',
            });
            shown.append(rect);
            target.append(shown);
            inst.add(shown);
        }
        setAttributes(shown.firstElementChild!, box);
    };
}
