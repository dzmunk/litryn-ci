// What every part of the canvas works from: the publication it is installed on, the ports to the
// session, and the gesture state the parts share. The native graph is read-only; the session's
// checked command owns all source and history work.
import type { CanvasChoice, CanvasFrame, CanvasObject } from '../../edits/object_change';
import type { PublishingChange, PublishingState } from '../../protocol';
import type { FreePreview, PlacementPreview } from '../../state/events';
import type { SvgFactory } from './svg';
import type { BoxDrag, BoxGrip } from '../../edits/box_resize';
import type { DrawnEnds } from '../../edits/drawn_line';
import type { LinePart } from './line_ends';
import type { PagePress, TextEnd } from '../../core/visual_text_press';
import type { PagePlaces } from './page_places';

export type CanvasTool = 'select' | 'frame' | 'image' | 'rectangle' | 'ellipse' | 'line' | 'crop';
export type CanvasContext = {
    key: string;
    document: string;
    revision: string;
    graph: PublishingState;
    root: Document;
    tool?: CanvasTool;
    guidesOnly?: boolean;
    /** View → Baseline grid lines: the document's grid drawn down every frame, screen-only. */
    gridLines?: boolean;
    /** The zoom the pages are shown at: the bands round each page are drawn at it. */
    zoom?: number;
    /** The image the Crop tool holds. */
    cropTarget?: string;
    /** The workspace's selected object, by its key. */
    selected?: string;
    /** The objects chosen together (Shift+click on the page, Ctrl+click in Layers), by key. */
    chosen?: readonly string[];
    /** Each object in text read on this publication, its command by its `story figure` (EDITOR_APP
     * "Objects in text"); none while unread. */
    inText?: ReadonlyMap<string, string>;
};

export interface CanvasPorts {
    context: () => CanvasContext | null;
    /** Whether a press made where nothing is drawn yet may wait for it to be: the canvas draws over
     * the pages shown, now or once their graph is read (not in a story's own view, nor with a graph
     * refused), and nothing typed is kept for recovery. */
    awaited?: () => boolean;
    /** Draws the canvas as the session now stands. */
    draw?: () => void;
    /** The key of the publication and source the controls stand on while a read alone holds the
     * session (no context then), else ''. A gesture under way on that key goes on. */
    held?: () => string;
    /** A press on an object or a group: it is the selection. A group's is once Layers has chosen
     * its row: true then, false when a later choice came first or its row is gone. */
    select: (object: CanvasChoice) => void | Promise<boolean>;
    /** Shift+click or Ctrl+click on an object or a group: added to the objects chosen, or taken
     * from them. */
    toggleChosen?: (object: CanvasChoice) => void;
    layerBlocked?: (id: string) => boolean;
    /** The Text tool's press on an object, or Escape in a frame's text: chooses it in the
     * Select tool, at once or (a promise of whether it did) once typed input has landed. */
    pick?: (object: CanvasObject) => boolean | Promise<boolean>;
    /** Enters a frame's text from its handle, standing on `context` (perhaps no longer current). */
    edit?: (object: CanvasObject, context: CanvasContext) => void;
    /** Sends a gesture's change; resolves whether the session took it: false when it was refused
     * or `context` is no longer the session's, whose publication then still shows. */
    change: (intention: PublishingChange, context: CanvasContext) => Promise<boolean>;
    /** A gesture that would overwrite these fields: nothing is sent until the author chooses. */
    relationship?: (
        bound: PublishingState['bindings'],
        intention: PublishingChange,
        context: CanvasContext,
    ) => void;
    report: (text: string, context: CanvasContext) => void;
    /** A click where a frame refused visual text paints: its text is edited in Source. */
    refusedText?: (frame: CanvasFrame, context: CanvasContext) => void;
    /** Proposes a new object drawn on `context`'s page; `handed` is called once the session has
     * the change, or once it is refused. */
    create?: (
        page: number,
        bounds: number[],
        context: CanvasContext,
        handed: () => void,
        settled?: (made: boolean) => void,
        ends?: DrawnEnds,
    ) => void;
    /** Whether the pages installed on paint an object written in text (EDITOR_APP "Objects in
     * text"): only then are their options read; `wanted` reads them whether or not they were wanted
     * before, as the handles of free ones are drawn by their commands. */
    readInText?: (painted: boolean, wanted?: boolean) => void;
    /** The transient displacement shown in Properties, never a command. */
    previewPlacement?: (preview: PlacementPreview) => void;
    previewFree?: (preview: FreePreview) => void;
    /** Tells `follow` the key of the object in text chosen ('' none), now and at each change,
     * until `signal` ends. */
    chosenInText?: (signal: AbortSignal, follow: (key: string) => void) => void;
    /** Selects the object in text `story figure`, one its pages paint, '' none; settled once it is the
     * selection. */
    selectInText?: (key: string) => unknown;
    /** A press on the page's text, not on an object in it: the object in text chosen is chosen no
     * more, and the caret the press places takes the text back, Select giving way to the Text tool;
     * Escape on the handle of the object in text `after` puts the caret just after its call. With
     * none chosen a press on no text (`stays`) leaves the tool as it is. */
    leaveInText?: (after?: string, stays?: boolean) => void;
    deleteInText?: (key: string) => void;
    /** A free line `story figure` dragged where written alone it would not stand, by how far its
     * start and end moved (inches), on `context`: written held in a group sized to it. */
    lineInGroup?: (
        key: string,
        move: { sx: number; sy: number; ex: number; ey: number },
        context: CanvasContext,
    ) => Promise<boolean>;
    action?: (action: 'delete' | 'thread', object: CanvasChoice, context: CanvasContext) => void;
    /** A right click on the object just selected, at `at` in the page's window: its menu, which
     * gives `layer` the keyboard when it closes. */
    menu?: (at: { clientX: number; clientY: number }, layer: SVGElement) => void;
}

/** The fields of a context whose change draws the canvas anew: one that differs in no other way
 * keeps what stands and draws the choice it names (overlay.ts `sync`). */
const IDENTITY = [
    'key',
    'root',
    'graph',
    'tool',
    'cropTarget',
    'guidesOnly',
    'gridLines',
    'zoom',
    'inText',
] as const;
export const sameContext = (a: CanvasContext | null | undefined, b: CanvasContext) =>
    !!a && IDENTITY.every((field) => a[field] === b[field]);

/** One installation on the current publication's pages; its listeners end with `signal`. */
export interface Installation {
    readonly context: CanvasContext;
    /** All the pages, in order; it draws over those near the view alone (near_pages.ts). */
    readonly pages: SVGSVGElement[];
    readonly near: ReadonlySet<SVGSVGElement>;
    /** The keys of the objects whose handles it draws wherever their pages stand (near_pages.ts
     * `heldKeys`). */
    readonly held: ReadonlySet<string>;
    readonly signal: AbortSignal;
    readonly svg: SvgFactory;
    readonly ports: CanvasPorts;
    /** Says `message` on the canvas line of this installation's publication. */
    report(message: string): void;
    /** Whether this installation's publication, tool and view are still the session's. */
    current(): boolean;
    /** Whether a gesture begun on it may go on: it is current, or its publication and source
     * still are while a read holds the session a moment. */
    kept(): boolean;
    /** `parent`'s element `key`, a `name`, drawn by this installation: the one the installation
     * before drew there while it still stands there, else a new one (kept.ts). */
    take<T extends keyof SVGElementTagNameMap>(
        parent: Element,
        key: string,
        name: T,
    ): SVGElementTagNameMap[T];
    /** `parent`'s element `key` as the copy of the page's paint `copy` is (kept.ts `keepCopy`). */
    keepCopy<T extends Element>(parent: Element, key: string, copy: T): T;
    /** Keeps a layer a gesture draws, to remove when the installation ends. */
    add(layer: SVGGElement): void;
    /** Drawn again on pages a publication painted before its graph is read (overlay.ts `standIn`):
     * the graph it holds names only these pages, those its installation drew that stand still. */
    readonly standIn?: ReadonlySet<SVGSVGElement>;
}

/** A gesture a new publication would end or refuse: a drag, crop or drawing under way, or a
 * drawing's proposal the session does not have yet. A completion is not adopted meanwhile. */
export const holding = (g: Gestures) => !!g.drag || !!g.crop || g.drawing || g.proposing > 0;

/** An object gesture under way: where the press started and the steps it has moved. */
type Drag = {
    pointer: number;
    frame: CanvasChoice;
    resize: boolean;
    angle?: number;
    box?: BoxDrag;
    /** The part of a line it takes, and the change that puts it where it now is: none for an end
     * at a place, which a resize takes to another. */
    part?: LinePart;
    put?: PublishingChange | null;
    x: number;
    y: number;
    dx: number;
    dy: number;
    /** A move carried onto another page (page_drop.ts), by its index: (dx, dy) reach its place
     * there, in that page's coordinates. */
    page?: number;
    /** The pointer stands over another page the object cannot go to: why, said at the release,
     * which leaves it where it was. */
    stays?: string;
};

/** A press made while earlier work is pending (EDITOR_APP "A press that meets pending work"),
 * held as the canvas's one waiting press: what is common to a press on an object and one in text.
 * It is shown busy at once and never dropped silently: one that cannot be taken says why. */
type PressLife = {
    pointer: number;
    x: number;
    y: number;
    down: boolean;
    /** No focus moved outside the page while the press waited: taken, it takes the keyboard. */
    keyboard: boolean;
    /** Where the pointer went while the press waited: the drag made then, if it was released. */
    to?: { x: number; y: number; shift?: boolean; alt?: boolean };
    timer: ReturnType<typeof setTimeout>;
    restore: () => void;
    /** The press's own lifetime: what hears its pointer ends when it is released, cancelled or
     * given up, or its document is replaced, never with an installation (waiting_press.ts). */
    ended: AbortController;
    /** The page it was last followed onto, and every document that hears its pointer. */
    page: Document;
    heard: Set<Document>;
    /** What a press taken still down moves, commits or gives up; null while it waits. */
    carrier: Carrier | null;
};

/** A press on an object while the canvas has no current graph (an edit's graph not yet read, or
 * another query in flight, while the handles drawn from the last graph still stand) waits for it,
 * shown as busy on what was pressed: the next installation selects the object of the same key, and
 * takes up the gesture if the pointer is still down. An object without an id is `#N` of its
 * revision, so it is found only in a graph of the same tree shape, and an id-less frame's
 * `@frameN` only in a graph of the same ordinal shape. One that cannot be taken says why on the
 * canvas line. */
export type ObjectPress = PressLife & {
    kind: 'object';
    document: string;
    key: string;
    shape: string;
    ordinals: string;
    /** The installation it was made on, or once one took it the one that did, with that one's
     * graph's `shape` and `ordinals`: as with a press begun there (`carryStarted`), a reading that
     * draws the canvas anew on its publication and source carries it on (overlay.ts `clear`), and
     * only a change of those ends it. */
    context: CanvasContext;
    layer: SVGGraphicsElement;
    resize: boolean;
    turn?: boolean;
    edge?: BoxGrip;
    /** The part of a line it takes (line_ends.ts). */
    part?: LinePart;
    /** For a press made before anything was drawn there: the part of the handle then found under
     * it, which says what it does, and whether it adds to the objects chosen (Shift, Ctrl). */
    on?: Element;
    adds?: boolean;
    /** A drawing's page as it stood when pressed (the matrix from the view to its inches,
     * page_places.ts): where on it the press and its drag were, wherever the page is when the
     * press is taken. */
    drawnOn?: DOMMatrix;
};

/** A press in the page's text while what was typed before it lands (text_press.ts): the typing's
 * continuation takes it in its turn, never an installation. */
export type TextPress = PressLife & {
    kind: 'text';
    /** Made where the canvas had yet to draw: what it draws there, once the press has its `turn`,
     * says whether a handle takes it or, `placed`, the text (press_turns.ts). */
    unplaced: boolean;
    turn?: boolean;
    placed(): void;
    /** The page's account of it, which the continuation carries. */
    described: PagePress;
    /** The tool it was made with: another chosen gives it up. */
    tool: string;
    /** The pages that show it busy. */
    busy: Set<Document>;
    released(page: Document, x: number, y: number): void;
    ends(why: TextEnd): void;
};

export type Press = ObjectPress | TextPress;

/** The gesture a press taken still down carries on. */
export type Carrier = {
    /** Whether the gesture still runs. */
    live(): boolean;
    move(event: PointerEvent): void;
    end(event: PointerEvent): void;
    cancel(event: PointerEvent): void;
};

/** An arrow on an object's handle: its steps across and down, and whether it sizes (Alt) rather
 * than moves (arrow_keys.ts). */
export type Arrow = { dx: number; dy: number; resize: boolean };

/** A handle arrows reach: its object's key, its layer, whether its object is chosen, and an arrow's
 * change, made from its own installation's graph. */
export type ArrowHandle = {
    key: string;
    layer: Element;
    chosen(): boolean;
    make(arrow: Arrow): void;
};

/** The gesture state the canvas's parts share across installations. */
export interface Gestures {
    /** Arrows pressed on the focused handle of the object `target` chosen while the handle was not
     * kept, with `tool` on `document`, its graph's ordinal shape `owners`: in the order pressed,
     * each kind's added up (`runs`), for the object's handle drawn last (`at`) to make once kept
     * (arrow_keys.ts). */
    nudge?: {
        target: string;
        tool: string;
        document: string;
        owners: string;
        runs: Arrow[];
        at: { inst: Installation; handle: ArrowHandle };
    };
    drag: Drag | null;
    crop: { pointer: number; x: number; y: number } | null;
    waiting: Press | null;
    /** A press taken still down, carried by the current installation, which a new one adopts. */
    carried: Press | null;
    /** A drawing tool or a free object's handle holds the pointer. */
    drawing: boolean;
    /** Finished drawings whose proposals the session has not yet taken: a publication adopted
     * meanwhile would refuse them. */
    proposing: number;
    /** The selected object's key, and the one to focus again after the next installation. */
    selected: string;
    focusFrame: string;
    focusFree?: string;
    /** The handle that has the keyboard, or its key once its layer went (keyboard_note.ts). */
    keyboard?: { key: string; text: boolean; layer?: Element };
    /** The current installation's objects by key, each taking a press that waited. */
    starts: Map<string, (press: ObjectPress) => void>;
    /** Where the pages stand for the gesture under way, read at its press: made when a gesture
     * first asks for them (page_places.ts `placesOf`). */
    places?: PagePlaces;
    /** Ends a waiting press, saying `message` if there is one; Escape gives it up (`escaped`). */
    release(message?: string, escaped?: boolean): void;
}

/** The gesture state of a canvas with nothing under way; `release` ends a waiting press. */
export function gestureState(release: Gestures['release']): Gestures {
    const g: Gestures = {
        drag: null,
        crop: null,
        drawing: false,
        proposing: 0,
        waiting: null,
        carried: null,
        selected: '',
        focusFrame: '',
        starts: new Map(),
        release,
    };
    return g;
}
