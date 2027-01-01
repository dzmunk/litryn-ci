// The pages the edits of a test bring (testing/held_completion.ts), and where the keyboard is.
import { NOWHERE } from '../transport';

const body = { id: 'body' };
const keyboardIn = (activeElement: unknown) =>
    Object.assign(globalThis, { document: { activeElement, body } });

/** The pages an edit brings, `show`n at once unless held, until shown; and where the keyboard is,
 * on the page's `frame`, in a field of the shell, or nowhere while the frame is replaced. */
export function heldPages(show: () => void, frame: unknown) {
    let held = false;
    const waiting: (() => void)[] = [];
    keyboardIn(frame);
    return {
        adopted: () => void (held ? waiting.push(show) : show()),
        controls: {
            holdPages: () => void (held = true),
            showPages() {
                held = false;
                for (const next of waiting.splice(0)) next();
            },
            keyboard: (onPage: boolean) => keyboardIn(onPage ? frame : { id: 'field' }),
            frameReplaced: () => keyboardIn(body),
        },
    };
}

/** A page that states no place it looks at and has no selection being dragged. */
export const still = { selecting: () => false, looks: () => NOWHERE };
