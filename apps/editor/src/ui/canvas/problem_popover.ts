// The offer a problem's mark makes beside it on the page (core/problem_marks.ts): each problem's
// text, Show in Source, and its quick fixes once the vocabulary is read. Escape, a choice or a
// press elsewhere closes it.
import { adoptSheet } from '../kit/adopt_sheet';
import css from './problem_popover.css?text';
import type { OfferedProblem, ProblemOffer } from '../../core/problem_marks';

adoptSheet(css);

/** A button: Show in Source, or the fix of kind `fix`. */
function action(label: string, run: () => void, close: () => void, fix?: string) {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'kit-button problem-popover__action';
    if (fix) {
        b.dataset.test = 'problem.fix';
        b.dataset.testKey = fix;
    } else b.dataset.test = 'problem.show';
    b.textContent = label;
    b.addEventListener('click', () => {
        if (!b.isConnected) return;
        close();
        run();
    });
    return b;
}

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
    const item = (problem: OfferedProblem) => {
        const row = document.createElement('div');
        row.className = 'problem-popover__item';
        const said = document.createElement('p');
        said.className = 'problem-popover__text';
        said.textContent = problem.text;
        const actions = document.createElement('div');
        actions.className = 'problem-popover__actions';
        actions.append(action('Show in Source', problem.show, close));
        row.append(said, actions);
        void problem.fixes.then((fixes) => {
            if (row.isConnected)
                for (const fix of fixes)
                    actions.append(action(fix.label, fix.apply, close, fix.kind));
        });
        return row;
    };
    return {
        show(problems, left, top) {
            const { popover, list } = parts();
            list.replaceChildren(...problems.map(item));
            popover.style.left = `${left}px`;
            popover.style.top = `${top}px`;
            popover.hidden = false;
            popover.querySelector<HTMLButtonElement>('button')?.focus();
        },
        close,
        contains: (node) => !!node && !!found && found.popover.contains(node),
    };
}
