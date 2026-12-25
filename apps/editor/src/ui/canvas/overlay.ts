// The canvas overlay on the page frame: temporary SVG controls drawn over the current
// publication's pages for the active tool (handles, guides, a drawing surface or the Crop tool),
// and the gesture under way. It owns nothing else: the native graph stays read-only, and the
// session's checked command owns all source and history work.
import './tools.css';
import { say } from '../../messages/say';
import { loadPart } from '../../state/code_parts';
import { forgetChoice } from './forget_choice';
import { baselineGrid, frameGuides } from './guides';
import {
    gestureState,
    holding,
    sameContext as same,
    type CanvasContext,
    type CanvasPorts,
    type Gestures,
    type Installation,
} from './installation';
import { followKeyboard, noteKeyboard, notePress } from './keyboard_note';
import { KeptElements } from './kept';
import { heldKeys, NearPages, paintsInText } from './near_pages';
import { pageEdges } from './page_edge';
import { pressedPointer } from './pointer';
import { installSmartPress, releaseInText } from './smart_press';
import { svgFactory } from './svg';
import { textPresses } from './text_press';
import {
    endPress,
    followPress,
    superseded,
    takePress,
    takesText,
    toolOf,
    waitAgain,
} from './waiting_press';

export type { CanvasContext, CanvasPorts, CanvasTool } from './installation';

// The frame mode's tools (frame_tools.ts), loaded when the page first shows its objects, and the
// Crop tool, loaded when first chosen; later refreshes install their controls synchronously.
type FrameTools = typeof import('./frame_tools');
interface Part<T> {
    readonly load: () => Promise<T>;
    loaded?: T;
}
const frameTools: Part<FrameTools> = { load: () => import('./frame_tools') };
const cropTool: Part<typeof import('./crop_tool')> = { load: () => import('./crop_tool') };

class CanvasOverlay {
    private installed: CanvasContext | null = null;
    private lifetime: AbortController | null = null;
    /** What the installations draw, kept from one to the next (kept.ts), and what a gesture drew. */
    private readonly kept = new KeptElements();
    private readonly drawn: SVGGElement[] = [];
    /** The pages the last installation drew, which its graph names (`standIn`). */
    private drawnOn: SVGSVGElement[] = [];
    /** The pages near the view, which alone it draws over (near_pages.ts). */
    private readonly near = new NearPages(() => this.nearMoved());
    /** What the choice was last kept for (forget_choice.ts). */
    private readonly seen = { document: '', shape: '', ordinals: '' };
    private readonly gestures: Gestures = gestureState((text, escaped) =>
        this.release(text, escaped ? 'escape' : ''),
    );
    /** The tool of the controls drawn, or kept for a refresh. */
    private tool = 'select';
    /** Whether each page last drawn over shows a paginate's text. */
    private flows: boolean[] = [];
    private standingIn = false;
    /** Draws the selection made elsewhere chosen, while the Select tool's handles stand: false
     * where one it names has no handle drawn, its page not drawn over (near_pages.ts). */
    private follow?: (key: string, rows: readonly string[]) => boolean;
    /** The pointer that pressed on the page, while it is down. */
    readonly pointer = pressedPointer();

    constructor(private readonly ports: CanvasPorts) {}

    /** Draws the controls for `context`, or with null retires them. A refresh (`keepPaint`)
     * keeps inert handles while a query runs; `mode` is the tool and view it keeps them for. */
    sync(
        context: CanvasContext | null,
        keepPaint = false,
        mode?: Pick<CanvasContext, 'tool' | 'guidesOnly'>,
    ) {
        noteKeyboard(this.gestures, this.installed?.root);
        if (context || mode) this.tool = toolOf(context ?? mode!);
        // Another tool, or a canvas retired whole, drops the arrows remembered (arrow_keys.ts).
        if (this.gestures.nudge?.tool !== this.tool || (!context && !keepPaint))
            delete this.gestures.nudge;
        if (this.tool !== 'select' && this.tool !== 'guides') delete this.gestures.focusFree;
        if (!context) return this.retire(keepPaint, mode);
        // Drawn again where a preview retired and installed again dropped the layers, where the
        // pages near the view changed, or a choice made elsewhere has no handle (near_pages.ts).
        const installed = this.installed;
        const stands =
            !this.standingIn &&
            same(installed, context) &&
            this.kept.layers().every((layer) => layer.isConnected);
        const choice = [context.selected ?? '', context.chosen ?? []] as const;
        if (stands && !this.near.changed() && this.follow?.(...choice) !== false)
            return this.take(installed!);
        const installing = this.redraw(context);
        if (stands) this.follow?.(...choice);
        return installing;
    }

    /** Draws the controls for `context` anew. */
    private redraw(context: CanvasContext) {
        const installed = this.installed;
        // Drawn again for the same tool on the same page frame, what stands is kept (kept.ts).
        this.clear(installed?.root === context.root && toolOf(installed!) === toolOf(context));
        forgetChoice(this.gestures, this.seen, context);
        return this.install(context);
    }

    /** The pages near the view changed: the controls are drawn over those near now, once no
     * gesture holds them off, while the installation is the session's (near_pages.ts). */
    private nearMoved() {
        const now = this.ports.context();
        if (this.gesturing() || this.moving()) this.near.again();
        else if (this.standingIn && this.installed) this.standIn(this.installed);
        else if (now && same(this.installed, now)) void this.sync(now);
    }

    /** A press waiting on its object, or a drag or crop under way: a session read now would end
     * it. A press in text waits for the continuation, which such a read never holds up. */
    gesturing() {
        const { waiting, carried } = this.gestures;
        return this.holding() || waiting?.kind === 'object' || carried?.kind === 'object';
    }

    /** Holds presses in the page's text until their turn (text_press.ts). */
    textPresses() {
        return textPresses(this.gestures, () => this.tool);
    }

    /** A press on the page, told before anything drawn over it takes it. */
    pressed(event: Event) {
        this.pointer.pressed(event);
        notePress(this.gestures, event);
        if (takesText(this.tool))
            releaseInText(event, this.kept.layers(), this.flows, this.ports.leaveInText);
    }

    /** A gesture a new publication would end or refuse (installation.ts `holding`). */
    holding() {
        return holding(this.gestures);
    }

    /** A drag, crop or drawing under way, which a new publication would end. A waiting press is
     * not: it waits for that publication. */
    moving() {
        return !!this.gestures.drag || !!this.gestures.crop || this.gestures.drawing;
    }

    /** Whether a gesture on `context` may go on: a read (the press's own, a reading of the
     * selection's typography) leaves no context for a moment but changes neither its publication
     * nor its source. */
    private keeps(context: CanvasContext) {
        const now = this.ports.context();
        return now ? same(now, context) : !!this.ports.held && this.ports.held() === context.key;
    }

    // Keep inert handles through publication refresh. Event handlers recheck the context;
    // retained outlines never authorize an object edit. A tool change is not a refresh:
    // unchanged pages keep their SVG nodes, so stale handles must be removed explicitly. A read
    // never ends a gesture: a press, drag or crop on the publication and source it holds goes
    // on, and one that has not moved goes on through any refresh, to be taken by what follows.
    private retire(keepPaint: boolean, mode?: Pick<CanvasContext, 'tool' | 'guidesOnly'>) {
        const { installed } = this;
        const drag = this.gestures.drag;
        if (
            keepPaint &&
            installed &&
            (!drag || (!drag.dx && !drag.dy && !drag.angle) || this.keeps(installed)) &&
            (!mode || (mode.tool === installed.tool && mode.guidesOnly === installed.guidesOnly))
        ) {
            if (this.kept.layers().some((layer) => !layer.isConnected)) this.standIn(installed);
            return;
        }
        // A press in text is ended only by its continuation, or as the rule says.
        if (this.gestures.waiting?.kind === 'object') this.release(say('canvas.select-again'));
        this.clear();
    }

    // A publication that replaced pages while its graph is unread took their layers with them. What
    // the pages' paint places is drawn again for an installation never current, where a press waits
    // for the next (waiting_press.ts): a drawing tool's surfaces (draw_tool.ts `press`), or with
    // Select or the Text tool the handles of the objects in text each page paints and, on a page
    // that stands, its objects' own, kept with the keyboard. A drawing under way stays as it is.
    private standIn(context: CanvasContext) {
        const { tool } = context;
        if (tool === 'crop' || this.moving()) return;
        this.lifetime?.abort();
        for (const layer of this.drawn.splice(0)) layer.remove();
        this.gestures.starts = new Map();
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        this.kept.begin(inst.svg);
        this.standingIn = true;
        // The pages' edges and the grid are drawn again at once, never blinking while it is read.
        pageEdges(inst);
        if (context.gridLines) baselineGrid(inst);
        // Before the frame tools' part has loaded there is nothing to draw again.
        const stands = new Set(inst.pages.filter((page, i) => this.drawnOn[i] === page));
        const waits = { ...inst, current: () => false, kept: () => false, standIn: stands };
        if (!tool || tool === 'select' || context.guidesOnly)
            frameTools.loaded?.installStandIns(waits, this.gestures, !!context.guidesOnly);
        else frameTools.loaded?.installDrawTool(waits, this.gestures);
        this.kept.settle();
    }

    private installation(context: CanvasContext): Installation {
        const pages = [...context.root.querySelectorAll<SVGSVGElement>('svg.page')];
        followKeyboard(this.gestures);
        return {
            context,
            pages,
            near: this.near.of(context.root, pages),
            held: heldKeys(this.gestures, context),
            signal: this.lifetime!.signal,
            svg: svgFactory(context.root),
            ports: this.ports,
            report: (message) => this.ports.report(message, context),
            current: () => same(this.ports.context(), context),
            kept: () => this.keeps(context),
            take: (parent, key, name) => this.kept.take(parent, key, name),
            keepCopy: (parent, key, copy) => this.kept.keepCopy(parent, key, copy),
            add: (layer) => void this.drawn.push(layer),
        };
    }

    private install(context: CanvasContext) {
        this.installed = context;
        this.pointer.follow(context.root);
        this.flows = context.graph.pages.map((page) => page.flow != null);
        // Another tool the person chose ends a waiting press without a word.
        const waiting = this.gestures.waiting;
        if (waiting && superseded(waiting, toolOf(context))) this.release('', 'tool');
        // A press still under way is heard on the new page from now on, taken or not.
        const pressing = this.gestures.waiting ?? this.gestures.carried;
        if (pressing) followPress(this.gestures, pressing, context.root);
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        this.drawnOn = inst.pages;
        this.kept.begin(inst.svg);
        pageEdges(inst);
        const select = !context.guidesOnly && (!context.tool || context.tool === 'select');
        // A free object's handle is drawn by its command: a line's ends, a box's eight grips.
        const { inText, free } = paintsInText(inst.pages);
        this.ports.readInText?.(
            inText,
            (select || !!context.guidesOnly) && !context.inText && free,
        );
        if (context.gridLines) baselineGrid(inst);
        if (context.guidesOnly) {
            frameGuides(inst);
            installSmartPress(inst, this.gestures);
            // The Text tool reaches shapes and pictures by their own handles.
            if (inText || context.graph.graphics.length || context.graph.images.length)
                this.withPart(
                    frameTools,
                    inst,
                    (t) => (this.follow = t.installReach(inst, this.gestures)),
                );
            else this.drawnBy(inst);
            return;
        }
        // Without its code (code_parts.ts says so) the Crop tool stays empty.
        if (context.tool === 'crop')
            return this.withPart(cropTool, inst, (t) => t.installCrop(inst, this.gestures));
        const drawing = !!context.tool && context.tool !== 'select';
        const draw = (tools: FrameTools) => this.frameTool(inst, tools, drawing);
        return this.withPart(frameTools, inst, draw, true);
    }

    /** Runs `draw` with the tools `part` holds (loaded on first use) while `inst` stands, then
     * gives a waiting press to what it drew; ones that cannot load clear the canvas where
     * `needed`. */
    private withPart<T>(
        part: Part<T>,
        inst: Installation,
        draw: (tools: T) => void,
        needed = false,
    ) {
        const use = (tools: T) => (draw(tools), this.drawnBy(inst), this.take(inst.context));
        if (part.loaded) return use(part.loaded);
        return loadPart(part.load).then(
            (loaded) => {
                part.loaded = loaded;
                if (this.live(inst)) use(loaded);
            },
            () => void (needed && this.live(inst) ? this.clear() : this.drawnBy(inst)),
        );
    }

    private live(inst: Installation) {
        return this.installed === inst.context && !inst.signal.aborted;
    }

    /** `inst` has drawn all it draws: what the one before drew and it did not goes (kept.ts). */
    private drawnBy(inst: Installation) {
        if (this.live(inst)) this.kept.settle();
    }

    /** A drawing tool's surfaces, or the select tool's handles. */
    private frameTool(inst: Installation, tools: FrameTools, drawing: boolean) {
        if (!drawing) return this.select(inst, tools);
        tools.installDrawTool(inst, this.gestures);
    }

    private select(inst: Installation, tool: FrameTools) {
        const { context } = inst;
        const handles = tool.installHandles(inst, this.gestures);
        if (!handles) {
            this.clear();
            inst.report(say('editor.still-updating'));
            return;
        }
        const { groups, follow } = handles;
        this.follow = follow;
        // The handle in text focused before a change takes the keyboard again (quiet_handle.ts).
        tool.installFreeHandles(inst, this.gestures);
        tool.installInTextHandles(inst, this.gestures);
        delete this.gestures.focusFree;
        // The keyboard's handle, kept (kept.ts), has it still; one drawn anew takes it now.
        const handle = groups.get(this.gestures.focusFrame);
        const host = context.root.defaultView?.frameElement;
        const keyed = host && host.ownerDocument.activeElement === host;
        if (keyed && handle !== context.root.activeElement) handle?.focus({ preventScroll: true });
        this.gestures.focusFrame = '';
    }

    /** Ends the installation; with `keep`, what it drew stays for the next to take (kept.ts). */
    private clear(keep = false) {
        const { installed, gestures } = this;
        // A press carried still down waits for the next installation, which adopts it, as when a
        // reading draws the canvas anew; a drag, crop or drawing whose publication or source
        // changed under it ends with this one, as does any other, and says so.
        const { carried } = gestures;
        if (
            carried?.kind === 'object' &&
            this.moving() &&
            this.ports.held?.() !== carried.context.key
        )
            endPress(gestures, carried);
        if (!waitAgain(gestures) && this.moving() && installed)
            this.ports.report(say('editor.changed-meanwhile'), installed);
        gestures.drag = gestures.crop = null;
        gestures.drawing = false;
        this.lifetime?.abort();
        this.lifetime = null;
        for (const layer of this.drawn.splice(0)) layer.remove();
        if (!keep) this.kept.clear();
        gestures.starts = new Map();
        this.standingIn = false;
        delete this.follow;
        this.installed = null;
    }

    /** Ends the waiting press, saying `message`; one in text is told why it ended. */
    private release(message = '', why: '' | 'escape' | 'tool' = '') {
        const press = this.gestures.waiting;
        if (!press) return;
        this.gestures.waiting = null;
        clearTimeout(press.timer);
        press.restore();
        endPress(this.gestures, press);
        if (press.kind === 'text') press.ends(why || (message ? 'late' : 'replaced'));
        else if (message) this.ports.report(message, press.context);
    }

    // Arrows remembered (none before the frame tools that draw their handles load) and a press that
    // waited are taken by `context`, the current installation, once still current after the sync
    // that made it so: a fresh installation, or the same one current again (arrow_keys.ts).
    private take(context: CanvasContext) {
        frameTools.loaded?.takeArrows(this.gestures, () => this.keeps(context));
        const press = this.gestures.waiting;
        if (press?.kind !== 'object') return;
        queueMicrotask(() => {
            if (this.gestures.waiting !== press || this.installed !== context) return;
            if (!same(this.ports.context(), context)) return;
            takePress(this.gestures, press, context, (m) => this.ports.report(m, context));
        });
    }
}

/** The canvas overlay of the page frame; `sync` follows the session's publication and tool. */
export function createCanvasOverlay(ports: CanvasPorts) {
    const overlay = new CanvasOverlay(ports);
    return {
        sync: overlay.sync.bind(overlay),
        gesturing: overlay.gesturing.bind(overlay),
        moving: overlay.moving.bind(overlay),
        pressed: overlay.pressed.bind(overlay),
        whenUp: overlay.pointer.whenUp,
        presses: overlay.textPresses(),
        holding: overlay.holding.bind(overlay),
    };
}
