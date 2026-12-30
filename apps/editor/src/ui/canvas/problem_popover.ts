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
        show(problems, details, acts, left, top) {
            const { popover, list } = parts();
            list.replaceChildren(
                ...problems.map((problem, i) => problemItem(problem, details[i]!, acts)),
            );
            popover.style.left = `${left}px`;
            popover.style.top = `${top}px`;
            popover.hidden = false;
            list.querySelector('button')?.focus();
        },
        close,
        contains: (node) => !!node && !!found && found.popover.contains(node),
    };
}
