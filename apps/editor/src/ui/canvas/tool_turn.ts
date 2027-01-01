// A tool pressed while what was typed is on its way to the page takes its turn behind it, as a
// command does (core/visual_turns.ts): it is chosen once the text it was pressed after stands there,
// and the keys typed after it wait for it. Text an input method is still composing refuses it, and
// keeps the keyboard.
import { say } from '../../messages/say';
import type { EditorPorts } from '../../editor_ports';

interface Typed {
    /** Whether anything typed has not landed, composed text included, and why that refuses. */
    pending(): boolean;
    busy(): Error;
    notice(why: string): void;
}

/** What takes a tool: `choose` runs at once, or in its turn. */
export function toolTurns(
    ports: Pick<EditorPorts, 'sourceComposition' | 'continuation' | 'inTurn'>,
    typed: Typed,
) {
    const composing = () => ports.sourceComposition || !ports.continuation.active;
    return {
        take(choose: () => void) {
            if (!typed.pending()) return choose();
            if (composing()) return typed.notice(typed.busy().message);
            const choice = async () => {
                choose();
                return true;
            };
            const taken = ports.inTurn(choice, { onPage: true });
            void taken.then((did) => void (did || typed.notice(say('input.command-again'))));
        },
        /** Keeps the keyboard on the page through a press on `button` while something typed is on
         * its way; the press itself still counts. */
        guard(button: HTMLElement) {
            button.addEventListener(
                'pointerdown',
                (event) => {
                    if (!typed.pending()) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                },
                true,
            );
        },
    };
}
