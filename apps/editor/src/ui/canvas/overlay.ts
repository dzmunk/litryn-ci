// The canvas overlay on the page frame: temporary SVG controls drawn over the current
// publication's pages for the active tool (handles, guides, a drawing surface or the Crop tool),
// and the gesture under way. It owns nothing else: the native graph stays read-only, and the
// session's checked command owns all source and history work.
import { ordinalKey, ordinalShape, treeShape } from '../../edits/geometry';
import { say } from '../../messages/say';
import { installCrop } from './crop_tool';
import { installDrawTool } from './draw_tool';
import { installFreeHandles } from './free_handles';
import { installInTextHandles } from './in_text_handles';
import { baselineGridLayers, frameGuides, inchRulers } from './guides';
import {
    holding,
    type CanvasContext,
    type CanvasPorts,
    type Gestures,
    type Installation,
} from './installation';
import { installHandles } from './object_handles';
import { svgFactory } from './svg';
import { endPress, followPress, waitAgain } from './waiting_press';

export type { CanvasContext, CanvasPorts, CanvasTool } from './installation';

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
// The tool a press is made with: a press waits only for an installation of the same tool.
const toolOf = (context: CanvasContext) =>
    context.guidesOnly ? 'guides' : context.tool || 'select';

class CanvasOverlay {
    private installed: CanvasContext | null = null;
    private lifetime: AbortController | null = null;
    private layers: SVGGElement[] = [];
    private documentId = '';
    private shape = '';
    private ordinals = '';
    private readonly gestures: Gestures;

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
            release: (message) => this.release(message),
        };
    }

    /** Draws the controls for `context`, or with null retires them. A refresh (`keepPaint`)
     * keeps inert handles while a query runs; `mode` is the tool and view it keeps them for. */
    sync(
        context: CanvasContext | null,
        keepPaint = false,
        mode?: Pick<CanvasContext, 'tool' | 'guidesOnly'>,
    ) {
        if (!context) return this.retire(keepPaint, mode);
        // A preview retired and installed again under the same publication may have dropped
        // the layers: then they are drawn again.
        const installed = this.installed;
        if (same(installed, context) && this.layers.every((layer) => layer.isConnected)) {
            this.take(installed!);
            return;
        }
        // The handle the person has focused keeps the focus through any installation again (a
        // reading of the objects in text installs once more after a publication's).
        const focused = installed?.root.activeElement as HTMLOrSVGElement | null | undefined;
        const held = focused?.dataset?.publishingObject;
        this.clear();
        if (held && !this.gestures.focusFrame) this.gestures.focusFrame = held;
        this.forget(context);
        this.install(context);
    }

    /** A press waiting on its object, or a drag or crop under way: a session read now would end
     * it. */
    gesturing() {
        return this.holding() || !!this.gestures.waiting || !!this.gestures.carried;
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
            (!drag || (!drag.dx && !drag.dy) || this.kept(installed)) &&
            (!mode || (mode.tool === installed.tool && mode.guidesOnly === installed.guidesOnly))
        ) {
            if (this.layers.some((layer) => !layer.isConnected)) this.standIn(installed);
            return;
        }
        this.release(say('canvas.select-again'));
        this.clear();
    }

    // A publication that replaced pages while its graph is still unread took their layers with
    // them. A drawing tool's surfaces are drawn again on the pages now shown, for an installation
    // never current: a press on one waits for the installation that follows, which takes it on the
    // same page (draw_tool.ts `press`). A drawing under way is left as it is.
    private standIn(context: CanvasContext) {
        const { tool } = context;
        if (context.guidesOnly || !tool || tool === 'select' || tool === 'crop' || this.moving())
            return;
        this.lifetime?.abort();
        for (const layer of this.layers) layer.remove();
        this.layers = [];
        this.gestures.starts = new Map();
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        installDrawTool({ ...inst, current: () => false, kept: () => false }, this.gestures);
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
        // Another tool the person chose ends a waiting press without a word.
        const waiting = this.gestures.waiting;
        if (waiting && toolOf(waiting.context) !== toolOf(context)) this.release();
        // A press still under way is heard on the new page from now on, taken or not.
        const pressing = this.gestures.waiting ?? this.gestures.carried;
        if (pressing) followPress(this.gestures, pressing, context.root);
        this.lifetime = new AbortController();
        const inst = this.installation(context);
        const select = !context.guidesOnly && (!context.tool || context.tool === 'select');
        this.ports.readInText?.(
            context.root.querySelectorAll('svg.page g[data-object]').length > 0,
            select && !context.inText && !!context.root.querySelector('svg.page g[data-free]'),
        );
        if (context.gridLines)
            this.layers.push(...baselineGridLayers(context.graph, inst.pages, context.root));
        if (context.guidesOnly) return frameGuides(inst);
        if (context.tool === 'crop') {
            installCrop(inst, this.gestures);
            return this.take(context);
        }
        if (context.tool && context.tool !== 'select') {
            installDrawTool(inst, this.gestures);
            return this.take(context);
        }
        const groups = installHandles(inst, this.gestures);
        if (!groups) {
            this.clear();
            inst.report(say('editor.still-updating'));
            return;
        }
        installFreeHandles(inst);
        installInTextHandles(inst);
        inchRulers(inst);
        const host = context.root.defaultView?.frameElement;
        const focus = this.gestures.focusFrame;
        if (focus && host && host.ownerDocument.activeElement === host)
            groups.get(focus)?.focus({ preventScroll: true });
        this.gestures.focusFrame = '';
        this.take(context);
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
        this.installed = null;
    }

    private release(message = '') {
        const press = this.gestures.waiting;
        if (!press) return;
        this.gestures.waiting = null;
        clearTimeout(press.timer);
        press.restore();
        endPress(this.gestures, press);
        if (message) this.ports.report(message, press.context);
    }

    // A press that waited is taken by `context`, the current installation of the select tool,
    // once it is still current after the sync that made it so (a fresh installation, or the same
    // one current again after a query ended).
    private take(context: CanvasContext) {
        const press = this.gestures.waiting;
        if (!press) return;
        queueMicrotask(() => {
            if (this.gestures.waiting !== press || this.installed !== context) return;
            if (!same(this.ports.context(), context)) return;
            this.gestures.waiting = null;
            clearTimeout(press.timer);
            press.restore();
            // Taken still down, its part carries it on; otherwise it ends here.
            if (press.document === context.document) {
                const reshaped =
                    (press.key.startsWith('#') && treeShape(context.graph) !== press.shape) ||
                    (ordinalKey(press.key) && ordinalShape(context.graph) !== press.ordinals);
                const start = reshaped ? undefined : this.gestures.starts.get(press.key);
                if (start) start(press);
                else this.ports.report(say('canvas.select-again'), context);
            }
            if (!press.carrier) endPress(this.gestures, press);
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
        holding: overlay.holding.bind(overlay),
    };
}
