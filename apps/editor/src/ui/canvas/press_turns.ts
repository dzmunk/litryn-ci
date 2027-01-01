// The canvas's part in a press on the page that cannot be taken at once (EDITOR_APP "A press that
// meets pending work"): whether one falls where the canvas has yet to draw, giving the press that
// waits to what is drawn, and ending it. One on a handle waits as waiting_press.ts holds it, one in
// the text as text_press.ts does; where nothing is drawn yet nobody knows which it is, so it waits
// as one in the text until its turn, and then for what the canvas draws there.
import type { TextPresses } from '../../core/visual_text_press';
import type { CanvasContext, CanvasPorts, Gestures, TextPress } from './installation';
import { notePress } from './keyboard_note';
import { objectAt, pressedText } from './smart_press';
import { textPresses } from './text_press';
import { endPress, takePress, takesText } from './waiting_press';

/** The canvas as a press finds it. */
interface Drawn {
    readonly tool: string;
    /** What it was last drawn for, null where it was retired whole. */
    readonly context: CanvasContext | null;
    /** What stands drawn on the pages. */
    readonly layers: readonly Element[];
    /** The pages last drawn over: a press on any other may be on an object not drawn there yet. */
    readonly over: ReadonlySet<Element>;
    /** Whether each page shows a paginate's text. */
    readonly flows: readonly boolean[];
    /** The frame mode's tools, once loaded. */
    readonly tools: typeof import('./frame_tools') | undefined;
}

export class PressTurns {
    /** The last press on the page fell where the canvas had yet to draw. */
    private unplaced = false;

    constructor(
        private readonly gestures: Gestures,
        private readonly ports: CanvasPorts,
        private readonly drawn: () => Drawn,
    ) {}

    /** The presses in text, held until their turn. */
    presses(): TextPresses {
        const tool = () => this.drawn().tool;
        return textPresses(this.gestures, tool, () => this.unplaced, this.ports.draw);
    }

    /** A press on the page, told before anything drawn over it takes it. */
    pressed(event: Event) {
        notePress(this.gestures, event);
        const { tool, layers, flows } = this.drawn();
        const at = takesText(tool) ? pressedText(event, layers) : null;
        this.unplaced = !!at?.page && this.yet(at.page, event as PointerEvent);
        if (at && !this.unplaced) this.ports.leaveInText?.(undefined, !flows[at.index]);
    }

    // Whether the canvas has yet to draw over the page pressed what may take the press: with Select
    // any handle, with the Text tool that of the object chosen, or of a shape or picture the page
    // paints there, as the graph last read stacks it with the text.
    private yet(page: Element, event: PointerEvent) {
        const { tool, context, over } = this.drawn();
        if (over.has(page) || !this.ports.awaited?.()) return false;
        if (tool === 'select') return true;
        if (!context || context.selected) return !!context;
        const pages = [...context.root.querySelectorAll<SVGSVGElement>('svg.page')];
        const { clientX, clientY, altKey } = event;
        return !!objectAt({ context, pages, ports: this.ports }, clientX, clientY, altKey);
    }

    /** The press that waits for what the canvas draws where it was made. */
    private get waiting() {
        const press = this.gestures.waiting;
        return press?.kind === 'text' && press.unplaced ? press : null;
    }

    /** Whether the typing waits for the canvas alone: the press whose turn has come is `waiting`. */
    placing() {
        return !!this.waiting?.turn;
    }

    /** Gives the press that waits to what was drawn for `context`, once that is `current` after the
     * sync that drew it: the handle it was made on, or what stands where it was made before. */
    take(context: CanvasContext, current: () => boolean) {
        const press = this.gestures.waiting;
        if (!press || (press.kind === 'text' && !this.placing())) return;
        queueMicrotask(() => {
            if (this.gestures.waiting !== press || !current()) return;
            if (press.kind === 'object')
                takePress(this.gestures, press, context, (m) => this.ports.report(m, context));
            else if (press.unplaced) this.place(press, context);
        });
    }

    /** Where the canvas draws nothing after all (`never`, or once it need not be awaited), the text
     * takes the press that waited for it. */
    undrawn(never = !this.ports.awaited?.()) {
        const press = this.waiting;
        if (never && press)
            queueMicrotask(() => void (this.waiting === press && this.place(press, null)));
    }

    // The handle now standing where `press` was made takes it, a press on it from then on
    // (placed_press.ts); with none there, the text does, in the press's turn among the keys.
    private place(press: TextPress, context: CanvasContext | null) {
        press.unplaced = false;
        const { tools, flows } = this.drawn();
        const object = context && tools?.onHandle(this.gestures, press, context);
        if (!object) {
            this.ports.leaveInText?.(undefined, !flows[press.described.page]);
            return press.placed();
        }
        this.release('', 'object');
        takePress(this.gestures, object, context, (m) => this.ports.report(m, context));
    }

    /** Ends the waiting press, saying `message`; one in text is told why it ended. */
    release(message = '', why: '' | 'escape' | 'tool' | 'object' = '') {
        const press = this.gestures.waiting;
        if (!press) return;
        this.gestures.waiting = null;
        clearTimeout(press.timer);
        press.restore();
        endPress(this.gestures, press);
        if (press.kind === 'text') press.ends(why || (message ? 'late' : 'replaced'));
        else if (message) this.ports.report(message, press.context);
    }
}
