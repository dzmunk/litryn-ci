// One-shot requests between owners (docs/EDITOR_APP.md, "One state owner"): a
// consumer decides whether to act. Emitting is synchronous, so a request lands before the
// emitter's next step, as the direct calls it replaces did.

import type { PublishingChange, PublishingState } from '../protocol';
import type { LeftTab } from './workspace_state';

/** An image the person has chosen for insertion at a text selection. */
export type InsertImage = (image: { digest: string; png: string }) => Promise<void>;

export type DialogName =
    | 'about'
    | 'examples'
    | 'new-publication'
    | 'document-info'
    | 'export'
    | 'new-style'
    | 'new-style-from-selection';
/** Properties, or a tab of the left panel. */
type PanelName = LeftTab | 'properties';
/** A tab of the dock under Properties. */
type DockTab = 'styles' | 'properties';
/** A verb of the Object menu: Layers acts on the selected objects. */
export type ObjectAction =
    | 'front'
    | 'forward'
    | 'backward'
    | 'back'
    | 'group'
    | 'ungroup'
    | 'isolate';
/** A Layers verb that changes the source: arranging and grouping. */
export type LayersVerb = 'delete' | Exclude<ObjectAction, 'isolate'>;
/** What a press on objects asks: Delete, Duplicate or a Layers verb (commands/object_actions.ts). */
export type Pressed = LayersVerb | 'duplicate';
/** A change planned on a graph read at the session's revision, with what follows it once written;
 * or why there is none ('': nothing to do). */
export type ObjectPlan = { change: PublishingChange; after?: () => void } | string;
/** Plans a press on the objects `keys` names in `graph`. */
export type ObjectPlanner = (graph: PublishingState, keys: readonly string[]) => ObjectPlan;
/** A verb of the Page menu: Pages acts on the page the selection is about. */
export type PageAction = 'add' | 'delete' | 'earlier' | 'later' | 'decorations';
/** Where the call of an object in text a change wrote starts, in UTF-16 units of the projection of
 * the revision it made. */
type ObjectWritten = { start: number; revision: string };
/** One target the Reference dialog lists: its kind, what names it, and what a reference to it
 * may show, the first the default. */
export interface ReferenceRow {
    kind: string;
    text: string;
    shows: readonly string[];
}
/** Insert › Reference…: the targets to choose from, what is shown at first, and what to do with
 * the person's choice, a row's index and what it shows. */
export interface ReferencePick {
    rows: readonly ReferenceRow[];
    shown: string;
    choose(index: number, shown: string): void;
}
/** A value an insert asks for before it is made (Link…'s address), in the editor's
 * own dialog. */
export interface AskValue {
    /** Keep spaces at the ends, as in code. */
    literal?: boolean;
    title: string;
    label: string;
    value: string;
    /** The confirming button's label: Insert, Link. */
    action: string;
    /** Makes the change with the answer; what refused it, which the dialog says and asks again. */
    choose(answer: string): Promise<string | null>;
}
/** Insert › Table… keeps both counts when the change is refused. */
export interface AskTable {
    title: string;
    action: string;
    columns: string;
    rows: string;
    choose(columns: string, rows: string): Promise<string | null>;
}
export type Ask = AskValue | AskTable;
/** Insert › Date…: each format as it prints today, and what to do with the person's choice, a
 * row's index and whether it updates when the document opens. */
export interface DatePick {
    rows: readonly string[];
    choose(index: number, update: boolean): void;
}
/** A menu verb for the owner that acts on it, with where to say why it did nothing ('' when
 * it acted). */
interface Verb<A> {
    action: A;
    done(reason: string): void;
}
/** Page-space displacement of a free object in inches, for display only. */
export type FreePreview = {
    key: string;
    document: string;
    revision: string;
    delta: { x: number; y: number; width: number; height: number } | null;
};

export type PlacementPreview = {
    key: string;
    publication: string;
    lengths: Readonly<Record<string, string>> | null;
};

/** Properties' Replace: the picture `key`, read on `seen`, takes `file`, kept in place (one Undo
 * step). */
export type ImageReplace = { key: string; document: string; seen: PublishingState; file: File };

type EditorEvents = {
    'placement-preview': PlacementPreview;
    'placement-preview-ready': undefined;
    'free-preview': FreePreview;
    'free-preview-ready': undefined;
    /** The canvas tool in force changed: the Text tool, or a frame-mode tool. */
    'tool-shown': string;
    /** Move focus to the source pane, unless a menu or dialog the person opened holds it. */
    'focus-source': undefined;
    /** Return the keyboard to the page or the source pane, whichever was in use. */
    'focus-page': undefined;
    /** Undo or Redo took an object's step: select the object whose source holds the restored
     * interval once the publication of that revision is read, and show it (edits/history_object). */
    'history-object': { from: number; to: number; revision: string };
    /** A change wrote an object in text (a free one moved, one set or dropped, a shape drawn or a
     * picture placed on a paginate's page, a free line's end dragged into a group): select the one
     * whose call starts at `start` once the publication of that revision is read (the session's
     * `writtenObjectStart`, EDITOR_APP "Objects in text"). */
    'object-written': ObjectWritten;
    'open-dialog': DialogName;
    'close-dialog': DialogName;
    'toggle-panel': PanelName;
    /** Shows the left panel on this tab. */
    'show-panel': LeftTab;
    /** Window › Styles: the dock shows the tab and takes the keyboard. */
    'show-dock': DockTab;
    /** The Properties menu's Advanced Publication: the story list, its composer and Refresh. */
    'show-advanced': undefined;
    /** File › Document Settings: select nothing, so Properties shows the page and the document. */
    'show-document': undefined;
    /** Page › Decorations…: Properties shows the page's Decorations section. */
    'show-decorations': undefined;
    /** An object's change Properties is about to send, so an object with no id that a new
     * group wraps stays selected (`#N` becomes `#N+1`); null when it was refused. */
    'object-change': PublishingChange | null;
    /** Properties' Add Label: the caret into the label of the line `key` on the page. */
    'label-line': string;
    'image-replace': ImageReplace;
    'insert-image': InsertImage;
    /** Layers' Isolate, on the rows selected. */
    'object-action': Verb<'isolate'>;
    /** What plans a press on objects (`rows`: Layers rows, else one object). */
    'object-plan': { action: Pressed; rows: boolean; done(planner: ObjectPlanner | string): void };
    /** Chooses on the page the object `key` names at the session's revision: why not, or ''. */
    'object-pick': { key: string; done(why: string): void };
    'page-action': Verb<PageAction>;
    /** Find on the page (Ctrl+F while the page holds the keyboard); true opens its Replace row. */
    'open-page-find': boolean;
    /** Opens the Reference dialog on these targets. */
    'pick-reference': ReferencePick;
    /** Opens the Date dialog on these formats. */
    'pick-date': DatePick;
    /** Opens the Ask dialog for a value or the dimensions of a table. */
    'ask-value': Ask;
    /** A right click on an object on the page, already selected: its menu opens at this point of
     * the window, and `back` gives the object the keyboard again when it closes. */
    'object-menu': { x: number; y: number; back: () => void };
    /** A right click on text: its menu opens at this point of the window. */
    'text-menu': { x: number; y: number; back: () => void };
};

export interface Events<E extends Record<string, unknown> = EditorEvents> {
    on<K extends keyof E>(name: K, handler: (payload: E[K]) => void): () => void;
    /** Calls every consumer of `name`; false when nothing consumes it. */
    emit<K extends keyof E>(name: K, ...payload: E[K] extends undefined ? [] : [E[K]]): boolean;
}

export function createEvents<E extends Record<string, unknown> = EditorEvents>(): Events<E> {
    const handlers = new Map<keyof E, Set<(payload: never) => void>>();
    return {
        on(name, handler) {
            const set = handlers.get(name) ?? new Set();
            handlers.set(name, set);
            set.add(handler as (payload: never) => void);
            return () => void set.delete(handler as (payload: never) => void);
        },
        emit(name, ...payload) {
            const set = handlers.get(name);
            if (!set?.size) return false;
            for (const handler of [...set]) (handler as (value: unknown) => void)(payload[0]);
            return true;
        },
    };
}
