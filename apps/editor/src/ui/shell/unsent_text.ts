// What the person typed on the page that reached no place in the text (VisualContinuation.unsent),
// at the top of Problems: the text itself, to read and copy, until it is dismissed or another
// document is opened. Dismissed, it is gone, and typing goes on as before it.
import { say } from '../../messages/say';

/** The typing kept (core/visual_continuation.ts). */
interface Keeper {
    readonly kept: { text: string; keys: boolean } | null;
    forgetKept(): void;
}

/** Draws `root` with what `keeper` keeps now; called with every drawing of the shell. */
export function unsentText(
    root: HTMLElement,
    keeper: Keeper,
    shell: { message(text: string, kind?: 'confirmation'): void; status(): void },
) {
    const text = root.querySelector('textarea')!,
        keys = root.querySelector<HTMLElement>('[data-test="problems.unsent-keys"]')!,
        copy = root.querySelector<HTMLButtonElement>('[data-test="problems.unsent-copy"]')!,
        dismiss = root.querySelector<HTMLButtonElement>('[data-test="problems.unsent-dismiss"]')!;
    copy.addEventListener('click', () => {
        navigator.clipboard.writeText(text.value).then(
            () => shell.message(say('input.copied'), 'confirmation'),
            () => {
                // The browser keeps the clipboard to itself: Ctrl+C takes the selected text.
                text.focus();
                text.select();
                shell.message(say('input.clipboard-denied'));
            },
        );
    });
    dismiss.addEventListener('click', () => {
        keeper.forgetKept();
        shell.message('');
        shell.status();
    });
    return () => {
        const { kept } = keeper;
        root.hidden = !kept;
        if (!kept) return;
        // Drawn only as it changes: a selection in it stays.
        if (text.value !== kept.text) text.value = kept.text;
        text.hidden = copy.hidden = !kept.text;
        keys.hidden = !kept.keys;
    };
}
