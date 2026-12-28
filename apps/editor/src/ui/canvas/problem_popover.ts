// The offer a problem's mark makes beside it on the page (core/problem_marks.ts): the problems it
// stands for, each as the Problems list shows it (ui/shell/problem_item.ts). Escape, a choice or a
// press elsewhere closes it.
import { adoptSheet } from '../kit/adopt_sheet';
import css from './problem_popover.css?text';
import type { ProblemOffer } from '../../core/problem_marks';
import { problemItem } from '../shell/problem_item';

adoptSheet(css);

/** The offer in the element `host` gives, which holds its list: looked up when first used, so
 * the offer can be made before the page is. */
export function createProblemPopover(host: () => HTMLElement): ProblemOffer {
    let found: { popover: HTMLElement; list: HTMLElement } | null = null;
    const parts = () => {
        if (found) return found;
        const popover = host();
        popover.addEventListener('keydown', (event) => {
            if (event.key === 'Escape') close();
        });
        found = { popover, list: popover.querySelector<HTMLElement>('#problem-popover-list')! };
        return found;
    };
    const close = () => {
        if (!found) return;
        found.popover.hidden = true;
        found.list.replaceChildren();
    };
    return {
        show(problems, acts, left, top) {
            const { popover, list } = parts();
            // The button in use, by its place, where the offer is drawn again with more to offer.
            const buttons = () => [...list.querySelectorAll('button')];
            const at = buttons().findIndex((b) => b === document.activeElement);
            list.replaceChildren(...problems.map((problem) => problemItem(problem, acts)));
            popover.style.left = `${left}px`;
            popover.style.top = `${top}px`;
            popover.hidden = false;
            buttons()[Math.max(0, at)]?.focus();
        },
        close,
        contains: (node) => !!node && !!found && found.popover.contains(node),
    };
}
