// The canvas's ports for an object's menu and for a line in text turned where it was dragged
// (ui/canvas/installation.ts): the menu opens in the window over the page, and the line's turn is
// the command object.line-in-group, its refusal said where the canvas says its own.
import type { Registry } from '../../commands/registry';
import type { Events } from '../../state/events';
import type { CanvasPorts } from './installation';

/** An object's menu at `at` in the page's window, which gives `layer` the keyboard when it closes. */
export function objectMenuPort(
    frame: () => HTMLIFrameElement,
    events: Events,
): CanvasPorts['menu'] {
    return ({ clientX, clientY }, layer) => {
        const f = frame();
        const r = f.getBoundingClientRect();
        events.emit('object-menu', {
            x: r.left + clientX,
            y: r.top + clientY,
            back: () => {
                f.focus({ preventScroll: true });
                if (layer.isConnected) layer.focus({ preventScroll: true });
            },
        });
    };
}

/** A free line `story figure` written held in a group sized to where it was dragged or drawn
 * (object.line-in-group), on the document and revision `at`; `refused` says why it was not. */
export function lineTurner(commands: Registry, refused: (reason: string) => void) {
    return (
        key: string,
        move: { sx: number; sy: number; ex: number; ey: number },
        at: { document: string; revision: string },
    ) =>
        commands
            .run('object.line-in-group', {
                key,
                move,
                document: at.document,
                revision: at.revision,
            })
            .then((outcome) => {
                if (outcome.kind === 'refused') refused(outcome.reason);
                return outcome.kind !== 'refused';
            });
}
