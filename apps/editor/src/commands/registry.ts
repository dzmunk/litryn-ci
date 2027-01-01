// The command registry (docs/EDITOR_APP.md, "The typed command and event flow"): one
// spec per command with its id in the hook grammar, label, keys and scope. Keys, menus and
// buttons run a command by id; its outcome goes to the feedback slice under the command's id, so
// the next attempt of that command, never a query, replaces it. Menus, the action bar and
// tooltips read a command's label, keys and state here, so each is written once.
import { type MessageKind, say, shown } from '../messages/say';
import type { Events } from '../state/events';
import type { EditorState, FeedbackState, Outcome } from '../state/slices';
import type { WorkspaceState, ZoomFit } from '../state/workspace_state';
import type { Store, Writer } from '../state/store';
import {
    keyLabel,
    resolveKey,
    type Binding,
    type KeyContext,
    type KeyEventLike,
    type Scope,
} from './keymap';
import type { CommandServices } from './services';

/** What a command may use: the core services, the workspace's writer, the events and the
 * notice line. */
export interface CommandContext {
    services: CommandServices;
    /** Moves focus between the source pane and the page (F6). */
    switchPane(): void;
    /** Opens or closes the source pane; the keyboard stays in the pane in use, or goes to the
     * page when the pane it was in closes. */
    sourcePane(open: boolean): void;
    /** Sets the canvas zoom: a scale, the width of the pane, or the whole page once. */
    zoom(value: ZoomChoice): void;
    /** Scrolls the canvas to the page before (-1) or after (1) the one it shows. */
    stepPage(by: -1 | 1): void;
    workspace: Writer<WorkspaceState>;
    state(): EditorState;
    events: Events;
    /** Shows a message: a refusal, beside the place it concerns, unless `kind` says it is a
     * confirmation (messages/say.ts). */
    notify(text: string, kind?: MessageKind): void;
}

/** A canvas zoom: a scale, the pane's width (kept as the pane resizes), or the whole page. */
export type ZoomChoice = number | ZoomFit;

/** Whether a control can act now: true, or why not (its tooltip). */
export type Availability = true | string;

export interface CommandSpec {
    id: string;
    label: string;
    scope: Scope;
    keys?: readonly string[];
    /** The keys a menu shows for a command whose keys the browser's own route runs (Cut, Copy,
     * Paste): shown, never bound. */
    shortcut?: string;
    /** The hook of its menu item, where a menu lists it. */
    menuTest?: string;
    /** True, or why the command cannot run now: a refused run records the reason. */
    enabled?(state: EditorState): Availability;
    /** It edits at the selection or steps history, so pressed on the page it takes its turn among
     * the keys typed there (EDITOR_APP "One keyboard owner"); `joins` those pressed straight
     * before it, each taking the step the last one left. */
    turn?: 'waits' | 'joins';
    /** Whether the page shows the caret wherever it is pressed (EDITOR_APP "The caret"): true for
     * what puts in, takes out, joins or moves content, or shows a place; false for what turns what
     * is there into something else, sets how it looks or edits nothing, which shows it only by a
     * key pressed on the page where it acts at the caret (`turn`). Every command answers. */
    shows: boolean | ((arg: unknown) => boolean);
    /** Whether its controls are enabled. A key still runs it: the session waits out a busy
     * queue for Undo, as it does for a key pressed while a render is running. */
    available?(state: EditorState): Availability;
    /** A ticked menu item or a pressed button. */
    checked?(state: EditorState): boolean | 'mixed' | undefined;
    /** A control shown only in some states (Download Source beside Save As). */
    hidden?(state: EditorState): boolean;
    /** Whether a menu shows why it is disabled on a line under its label, read before it is tried,
     * rather than in its tooltip alone. */
    says?(state: EditorState): boolean;
    /** A label that names the state (Save As… where the browser saves in place). */
    title?(state: EditorState): string;
    run?(context: CommandContext, arg?: unknown): Promise<Outcome | void> | Outcome | void;
}

/** Whether a key two commands share is this one's in `state`: a text command's wherever text is
 * worked at, though its formats are still being read or it can only say why not. */
const acts = (spec: CommandSpec, state: EditorState) =>
    (spec.enabled?.(state) ?? true) === true &&
    (spec.scope !== 'text' || state.selection.subject.kind === 'text');

/** A command's control as a menu item or a verb shows it now. */
interface Presentation {
    label: string;
    /** The keys as the menu's shortcut column shows them. */
    shortcut: string;
    /** Why it cannot act now, or '' when it can. */
    disabled: string;
    checked?: boolean | 'mixed';
    hidden: boolean;
    /** Its menu item says why it is disabled. */
    says: boolean;
}

export interface Registry {
    /** Runs it. `aloud`: the control that asks shows no refusal of its own (a menu's item, a
     * toolbar's field), so the notice line says why it was refused. */
    run(id: string, arg?: unknown, aloud?: boolean): Promise<Outcome>;
    spec(id: string): CommandSpec | undefined;
    /** "Label (keys)" for a tooltip. */
    title(id: string): string;
    present(id: string, state: EditorState): Presentation;
    /** The command a key event runs in a context, or null: of two bound to it there, the one
     * that can act now (keymap.ts `resolveKey`). */
    match(event: KeyEventLike, context: KeyContext): string | null;
}

function presentation(spec: CommandSpec, state: EditorState, mac: boolean): Presentation {
    const enabled = spec.enabled?.(state) ?? true;
    const available = enabled === true ? (spec.available?.(state) ?? true) : enabled;
    const checked = spec.checked?.(state);
    return {
        label: spec.title?.(state) ?? spec.label,
        shortcut:
            (spec.keys?.[0] ?? spec.shortcut)
                ? keyLabel((spec.keys?.[0] ?? spec.shortcut)!, mac)
                : '',
        disabled: available === true ? '' : available,
        ...(checked === undefined ? {} : { checked }),
        hidden: spec.hidden?.(state) ?? false,
        says: spec.says?.(state) ?? false,
    };
}

export function createRegistry(
    specs: readonly CommandSpec[],
    context: CommandContext,
    store: Store<EditorState>,
    feedback: Writer<FeedbackState>,
    mac = false,
): Registry {
    const byId = new Map(specs.map((spec) => [spec.id, spec]));
    if (byId.size !== specs.length) throw Error('Duplicate command id');
    const bindings: Binding[] = specs.flatMap((spec) =>
        (spec.keys ?? []).map((keys) => ({ id: spec.id, keys, scope: spec.scope })),
    );
    const record = (id: string, outcome: Outcome) => {
        feedback.set({ outcomes: { ...store.get().feedback.outcomes, [id]: outcome } });
        return outcome;
    };
    async function attempt(spec: CommandSpec, arg: unknown, aloud: boolean): Promise<Outcome> {
        const enabled = spec.enabled?.(store.get()) ?? true;
        if (enabled !== true) {
            context.notify(enabled);
            return { kind: 'refused', reason: enabled };
        }
        try {
            const outcome = (await spec.run?.(context, arg)) ?? { kind: 'ok' };
            if (aloud && outcome.kind === 'refused') context.notify(outcome.reason);
            return outcome;
        } catch (error) {
            const reason = shown(error);
            context.notify(reason);
            return { kind: 'refused', reason };
        }
    }
    const known = (id: string) => {
        const spec = byId.get(id);
        if (!spec) throw Error(`Unknown command: ${id}`);
        return spec;
    };
    return {
        async run(id, arg, aloud = false) {
            const spec = known(id);
            const shows = typeof spec.shows === 'function' ? spec.shows(arg) : spec.shows;
            if (spec.turn || shows) context.services.input.asksCaret(shows);
            if (!spec.turn) return record(id, await attempt(spec, arg, aloud));
            const outcome = await context.services.input.inTurn(() => attempt(spec, arg, aloud), {
                joins: spec.turn === 'joins',
            });
            return record(id, outcome ?? { kind: 'refused', reason: say('input.command-again') });
        },
        spec: (id) => byId.get(id),
        title(id) {
            const spec = byId.get(id);
            if (!spec) return '';
            const keys = (spec.keys ?? []).map((k) => keyLabel(k, mac));
            return keys.length ? `${spec.label} (${keys.join(', ')})` : spec.label;
        },
        present: (id, state) => presentation(known(id), state, mac),
        match: (event, where) =>
            resolveKey(bindings, event, where, (id) => acts(known(id), store.get())),
    };
}
