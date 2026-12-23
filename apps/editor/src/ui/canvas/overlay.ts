// The canvas overlay on the page frame: temporary SVG controls drawn over the current
// publication's pages for the active tool (handles, guides, a drawing surface or the Crop tool),
// and the gesture under way. It owns nothing else: the native graph stays read-only, and the
// session's checked command owns all source and history work.
import './tools.css';
import { ordinalKey, ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import { loadPart } from '../../state/code_parts';
import { baselineGridLayers, frameGuides, inchRulers } from './guides';
import {
    holding,
    type CanvasContext,
    type CanvasPorts,
    type Gestures,
    type Installation,
} from './installation';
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

// Load the tools only on first use. Later refreshes install their controls synchronously.
// The frame mode's tools (frame_tools.ts), loaded when the page first shows its objects.
type FrameTools = typeof import('./frame_tools');
let frameTools: FrameTools | undefined;
let cropTool: typeof import('./crop_tool') | undefined;

const IDENTITY = [
    'key',
    'root',
    'graph',
    'tool',
    'cropTarget',
    'guidesOnly',
    'gridLines',
    'inText',
] as const;
const same = (a: CanvasContext | null | undefined, b: CanvasContext) =>
    !!a && IDENTITY.every((field) => a[field] === b[field]);
class CanvasOverlay {
    private installed: CanvasContext | null = null;
    private lifetime: AbortController | null = null;
    private layers: SVGGElement[] = [];
    private documentId = '';
    private shape = '';
    private ordinals = '';
    private readonly gestures: Gestures;
    /** The tool of the controls drawn, or kept for a refresh. */
    private tool = 'select';
    /** Whether each page last drawn over shows a paginate's text. */
    private flows: boolean[] = [];
    private standingIn = false;
    private takeNudge?: () => void;
    /** Draws the selection made elsewhere chosen, while the Select tool's handles stand. */
    private follow?: (key: string, rows: readonly string[]) => void;

    constructor(private readonly ports: CanvasPorts) {
        this.gestures = {
            drag: null,
            crop: null,
            drawing: false,
            proposing: 0,
            waiting: null,
            carried: null,
            selected: '',
            focusFrame: '',
            starts: new Map(),
            release: (message, escaped) => this.release(message, escaped ? 'escape' : ''),
        };
    }

    /** Draws the controls for `context`, or with null retires them. A refresh (`keepPaint`)
     * keeps inert handles while a query runs; `mode` is the tool and view it keeps them for. */
    sync(
        context: CanvasContext | null,
        keepPaint = false,
        mode?: Pick<CanvasContext, 'tool' | 'guidesOnly'>,
    ) {
        if (context || mode) this.tool = toolOf(context ?? mode!);
        if (this.tool !== 'select' || (!context && !keepPaint)) delete this.gestures.nudge;
        if (this.tool !== 'select' && this.tool !== 'guides') delete this.gestures.focusFree;
        if (!context) return this.retire(keepPaint, mode);
        // A preview retired and installed again under the same publication may have dropped
        // the layers: then they are drawn again.
        const installed = this.installed;
        if (
            !this.standingIn &&
            same(installed, context) &&
            this.layers.every((layer) => layer.isConnected)
        ) {
            this.follow?.(context.selected ?? '', context.chosen ?? []);
            this.take(installed!);
            return;
        }
        // The handle the person has focused keeps the focus through any installation again (a
        // reading of the objects in text installs once more after a publication's).
        const held = (installed?.root.activeElement as HTMLOrSVGElement | null)?.dataset ?? {};
        this.clear();
        if (held.publishingObject) this.gestures.focusFrame ||= held.publishingObject;
        const inText = held.publishingFree ?? held.publishingInText;
        if (inText) this.gestures.focusFree ??= inText;
        this.forget(context);
        return this.install(context);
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
        if (takesText(this.tool))
            releaseInText(event, this.layers, this.flows, this.ports.leaveInText);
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
    private kept(context: CanvasContext) {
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
            (!drag || (!drag.dx && !drag.dy && !drag.angle) || this.kept(installed)) &&
            (!mode || (mode.tool === installed.tool && mode.guidesOnly === installed.guidesOnly))
        ) {
            if (this.layers.some((layer) => !layer.isConnected)) this.standIn(installed);
            return;
        }
        // A press in text is ended only by its continuation, or as the rule says.
        if (this.gestures.waiting?.kind === 'object') this.release(say('canvas.select-again'));
        this.clear();
    }

    // A publication that replaced pages while its graph is still unread took their layers with
    // them. What the new pages' own paint places is drawn again on them, for an installation never
    // current: a press there waits for the installation that follows, which takes it, on the object
    // or page it was made on (waiting_press.ts). A drawing tool's surfaces (draw_tool.ts `press`);
    // with Select or the Text tool the handles of the objects in text, which each page paints, never
    // a page object's, which the unread graph places. A drawing under way is left as it is.
    private standIn(context: CanvasContext) {
        const { tool } = context;
        if (tool === 'crop' || this.moving()) return;
        this.lifetime?.abort();
        for (const layer of this.layers) layer.remove();
        this.layers = [];
        this.gestures.starts = new Map();
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        this.standingIn = true;
        // The rulers and the grid are drawn again at once, never blinking off while it is read.
        if (context.gridLines)
            this.layers.push(...baselineGridLayers(context.graph, inst.pages, context.root));
        inchRulers(inst);
        // Before the frame tools' part has loaded there is nothing to draw again.
        const waits = { ...inst, current: () => false, kept: () => false, standIn: true };
        if (!tool || tool === 'select' || context.guidesOnly)
            frameTools?.installInTextStandIns(waits, this.gestures, !!context.guidesOnly);
        else frameTools?.installDrawTool(waits, this.gestures);
    }

    private installation(context: CanvasContext): Installation {
        return {
            context,
            pages: [...context.root.querySelectorAll<SVGSVGElement>('svg.page')],
            signal: this.lifetime!.signal,
            svg: svgFactory(context.root),
            ports: this.ports,
            report: (message) => this.ports.report(message, context),
            current: () => same(this.ports.context(), context),
            kept: () => this.kept(context),
            add: (layer) => this.layers.push(layer),
        };
    }

    // A new document forgets the selection. An object with no id is `#N` of one revision: after
    // the tree changes shape, N may be another object, so that choice is dropped; an id-less
    // frame's `@frameN` likewise, once an id-less one is written before it.
    private forget(context: CanvasContext) {
        const g = this.gestures;
        if (this.documentId !== context.document) {
            g.selected = g.focusFrame = '';
            delete g.focusFree;
            this.documentId = context.document;
        }
        const shape = treeShape(context.graph);
        if (
            shape !== this.shape ||
            (g.selected.startsWith('#') && context.selected !== g.selected)
        ) {
            if (g.selected.startsWith('#')) g.selected = '';
            if (g.focusFrame.startsWith('#')) g.focusFrame = '';
            this.shape = shape;
        }
        const numbered = ordinalShape(context.graph);
        if (
            numbered !== this.ordinals ||
            (ordinalKey(g.selected) && context.selected !== g.selected)
        ) {
            if (ordinalKey(g.selected)) g.selected = '';
            if (ordinalKey(g.focusFrame)) g.focusFrame = '';
            this.ordinals = numbered;
        }
    }

    private install(context: CanvasContext) {
        this.installed = context;
        this.flows = context.graph.pages.map((page) => page.flow != null);
        // Another tool the person chose ends a waiting press without a word.
        const waiting = this.gestures.waiting;
        if (waiting && superseded(waiting, toolOf(context))) this.release('', 'tool');
        // A press still under way is heard on the new page from now on, taken or not.
        const pressing = this.gestures.waiting ?? this.gestures.carried;
        if (pressing) followPress(this.gestures, pressing, context.root);
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        const select = !context.guidesOnly && (!context.tool || context.tool === 'select');
        const inText = context.root.querySelectorAll('svg.page g[data-object]').length > 0;
        // A free object's handle is drawn by its command: a line's ends, a box's eight grips.
        this.ports.readInText?.(
            inText,
            (select || !!context.guidesOnly) &&
                !context.inText &&
                !!context.root.querySelector('svg.page g[data-free]'),
        );
        if (context.gridLines)
            this.layers.push(...baselineGridLayers(context.graph, inst.pages, context.root));
        if (context.guidesOnly) {
            frameGuides(inst);
            installSmartPress(inst, this.gestures);
            // The Text tool reaches shapes and pictures by their own handles.
            if (inText || context.graph.graphics.length || context.graph.images.length)
                this.withTools(inst, (t) => (this.follow = t.installReach(inst, this.gestures)));
            return;
        }
        if (context.tool === 'crop') return this.installCrop(context, inst);
        const drawing = !!context.tool && context.tool !== 'select';
        return this.withTools(inst, (tools) => this.frameTool(inst, tools, drawing), true);
    }

    /** Runs `draw` with the frame tools (loaded on first use) while `inst` stands, then gives a
     * waiting press to what it drew; one that cannot load clears the canvas where `needed`. */
    private withTools(inst: Installation, draw: (tools: FrameTools) => void, needed = false) {
        const use = (tools: FrameTools) => (draw(tools), this.take(inst.context));
        if (frameTools) return use(frameTools);
        const live = () => this.installed === inst.context && !inst.signal.aborted;
        return loadPart(() => import('./frame_tools')).then(
            (loaded) => {
                frameTools = loaded;
                if (live()) use(loaded);
            },
            () => void (needed && live() && this.clear()),
        );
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
        const { groups, takeNudge, follow } = handles;
        this.takeNudge = takeNudge;
        this.follow = follow;
        // The handle in text focused before a change takes the keyboard again (quiet_handle.ts).
        tool.installFreeHandles(inst, this.gestures);
        tool.installInTextHandles(inst, this.gestures);
        delete this.gestures.focusFree;
        inchRulers(inst);
        const host = context.root.defaultView?.frameElement;
        const focus = this.gestures.focusFrame;
        if (focus && host && host.ownerDocument.activeElement === host)
            groups.get(focus)?.focus({ preventScroll: true });
        this.gestures.focusFrame = '';
    }

    /** The Crop tool, its code loaded when the tool is first chosen. */
    private installCrop(context: CanvasContext, inst: Installation) {
        if (cropTool) {
            cropTool.installCrop(inst, this.gestures);
            return this.take(context);
        }
        // A part that cannot load has said so (state/code_parts.ts); the tool stays empty.
        void loadPart(() => import('./crop_tool')).then(
            (loaded) => {
                cropTool = loaded;
                if (this.installed !== context || inst.signal.aborted) return;
                loaded.installCrop(inst, this.gestures);
                this.take(context);
            },
            () => undefined,
        );
    }

    private clear() {
        const { installed, gestures } = this;
        // A press carried still down waits for the next installation, which adopts it; any other
        // drag or crop ends with this one.
        if (!waitAgain(gestures) && this.moving() && installed)
            this.ports.report(say('editor.changed-meanwhile'), installed);
        gestures.drag = gestures.crop = null;
        gestures.drawing = false;
        this.lifetime?.abort();
        this.lifetime = null;
        for (const layer of this.layers) layer.remove();
        this.layers = [];
        gestures.starts = new Map();
        this.standingIn = false;
        delete this.takeNudge;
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

    // A press that waited is taken by `context`, the current installation of the select tool,
    // once it is still current after the sync that made it so (a fresh installation, or the same
    // one current again after a query ended).
    private take(context: CanvasContext) {
        this.takeNudge?.();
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
        presses: overlay.textPresses(),
        holding: overlay.holding.bind(overlay),
    };
}
