// Keys to commands (docs/EDITOR_APP.md, "The typed command and event flow"; the
// keyboard map of the workspace design): letters match `event.key` (with `event.code` on a
// layout whose letters are not Latin), digits, Equal, brackets and backquote match `event.code`, other
// punctuation matches the character the layout prints, `+` on any key but Equal (the keypad's, or
// a layout's own + key). A Ctrl+Alt chord that types an AltGr character is typed, not taken, and
// nothing is taken during a composition.

import type { Subject } from '../state/slices';

/** Where a key was pressed: the page's text input, text (the source pane, or no field), a form
 * field, or an object selection without a caret. */
export type KeyContext = 'page' | 'text' | 'field' | 'object';

/** The Source pane and the page's text input keep their keys even while
 * the selection changes. Form fields never inherit object shortcuts. */
export function keyContext(
    event: KeyboardEvent,
    source: HTMLElement | undefined,
    subject: Subject,
    pageHeld = subject.kind === 'text',
): KeyContext {
    const target = event.target as Element | null;
    if (target && source?.contains(target)) return 'text';
    // The page's text input, once the page holds the keyboard (`pageHeld`), is the page's; before,
    // its Tab moves the keyboard on, as any control's does, so the keyboard is never held there.
    if (target?.closest?.('input, textarea, select, [role="textbox"]'))
        return target.ownerDocument === document ? 'field' : pageHeld ? 'page' : 'text';
    return subject.kind === 'object' && (subject.key || subject.rows?.length) ? 'object' : 'text';
}

/** Where a binding applies: everywhere, in text (on the page or in Source), on the page's text
 * alone (Tab, which Source keeps for its indent), or on an object selection. */
export type Scope = 'application' | 'text' | 'page' | 'object';

export interface KeyEventLike {
    key: string;
    code: string;
    ctrlKey: boolean;
    metaKey: boolean;
    altKey: boolean;
    shiftKey: boolean;
    isComposing?: boolean;
    keyCode?: number;
    getModifierState?(key: string): boolean;
}

/** A parsed binding. `Ctrl` is Ctrl or ⌘; `Control` is the Control key alone. */
interface Chord {
    ctrl: boolean;
    controlOnly: boolean;
    alt: boolean;
    shift: boolean;
    key: string;
    code: string | null;
}

/** The names a browser gives the keys that print no character. */
const NAMED = /^(Tab|Enter|Escape|Backspace|Delete|Home|End|PageUp|PageDown|Arrow\w+|F\d+)$/;

export function parseChord(spelled: string): Chord {
    // The key comes last, after the modifiers; `+` itself is written after its own (Ctrl++).
    const at = spelled.endsWith('++') ? spelled.length - 1 : spelled.lastIndexOf('+') + 1;
    const name = spelled.slice(at);
    const parts = at ? spelled.slice(0, at - 1).split('+') : [];
    const has = (m: string) => parts.includes(m);
    const known = parts.every((m) => ['Ctrl', 'Control', 'Alt', 'Shift'].includes(m));
    const letter = /^[A-Z]$/.test(name);
    // An arrow is written by its direction (Alt+Shift+Right), as menus show it.
    const key = letter ? name.toLowerCase() : name.replace(/^(Left|Right|Up|Down)$/, 'Arrow$1');
    if (!known || !(key.length === 1 || NAMED.test(key)))
        throw Error(`Not a key binding: ${spelled}`);
    const code = letter
        ? `Key${name}`
        : /^[0-9]$/.test(name)
          ? `Digit${name}`
          : name === '`'
            ? 'Backquote'
            : null;
    return {
        ctrl: has('Ctrl') || has('Control'),
        controlOnly: has('Control'),
        alt: has('Alt'),
        shift: has('Shift'),
        key,
        code,
    };
}

const isComposing = (event: KeyEventLike) => !!event.isComposing || event.keyCode === 229;

/** A Ctrl+Alt (AltGr) chord that produces a character other than a Latin letter or digit: the
 * layout types it, so no binding takes it. */
export function typesAltGrCharacter(event: KeyEventLike) {
    if (event.getModifierState?.('AltGraph')) return true;
    return (
        event.ctrlKey && event.altKey && event.key.length === 1 && !/^[a-z0-9]$/i.test(event.key)
    );
}

function matchesChord(chord: Chord, event: KeyEventLike) {
    const ctrl = chord.controlOnly
        ? event.ctrlKey && !event.metaKey
        : event.ctrlKey || event.metaKey;
    if (ctrl !== chord.ctrl || event.altKey !== chord.alt) return false;
    if (chord.alt && chord.ctrl && typesAltGrCharacter(event)) return false;
    if (chord.code?.startsWith('Key')) {
        if (event.shiftKey !== chord.shift) return false;
        const latin = /^[a-z]$/i.test(event.key);
        return latin ? event.key.toLowerCase() === chord.key : event.code === chord.code;
    }
    if (chord.code) return event.shiftKey === chord.shift && event.code === chord.code;
    // Shift moves to the very front or back. On US keyboards it prints a brace. A key printing `+`
    // is Zoom In's, though it stands where `]` does (German).
    if (chord.key === '[' || chord.key === ']') {
        const left = chord.key === '[';
        return (
            event.shiftKey === chord.shift &&
            event.key !== '+' &&
            (event.code === (left ? 'BracketLeft' : 'BracketRight') ||
                event.key === chord.key ||
                (chord.shift && event.key === (left ? '{' : '}')))
        );
    }
    // `+` wherever a layout prints it: the keypad's, or a key of its own (Danish, German). Shift on
    // Equal prints it on other layouts, where Equal's own chords take it.
    if (chord.key === '+') return event.key === '+' && event.code !== 'Equal';
    // Shift is part of the command on Equal. A layout needing Shift to
    // print '=' elsewhere still has the printed subscript chord.
    if (chord.key === '=') {
        if (event.code === 'Equal' || !event.code)
            return (
                event.shiftKey === chord.shift &&
                (event.code === 'Equal' || event.key === '=' || event.key === '+')
            );
        return event.key === '=' && !chord.shift;
    }
    // Punctuation: the printed character decides; a layout may need Shift to print it.
    if (chord.key.length === 1) return event.key === chord.key;
    return event.shiftKey === chord.shift && event.key === chord.key;
}

export interface Binding {
    id: string;
    keys: string;
    scope: Scope;
}

const admits = (scope: Scope, context: KeyContext) =>
    scope === 'application' ||
    (scope === 'text'
        ? context === 'text' || context === 'page'
        : scope === 'page'
          ? context === 'page'
          : context === 'object');

// How far a scope reaches: of two commands bound to one key, the nearer is asked first.
const REACH: Record<Scope, number> = { page: 0, object: 0, text: 1, application: 2 };

/** The command a key event runs in a context, or null. A key bound to more than one command
 * there runs the nearest scope's whose place it is (`acts`), so Ctrl+= makes text subscript at a
 * caret and zooms in where there is none; when it is none's, the nearest, which says why. */
export function resolveKey(
    bindings: readonly Binding[],
    event: KeyEventLike,
    context: KeyContext,
    acts: (id: string) => boolean = () => true,
) {
    if (isComposing(event)) return null;
    const bound = bindings
        .filter((b) => admits(b.scope, context) && matchesChord(parseChord(b.keys), event))
        .sort((a, b) => REACH[a.scope] - REACH[b.scope]);
    return (bound.find((b) => acts(b.id)) ?? bound[0])?.id ?? null;
}

/** A binding as menus, tooltips and the shortcut list show it: Ctrl, or ⌘ on macOS, where
 * `Control` stays the Control key. */
export const keyLabel = (spelled: string, mac = false) =>
    spelled.replace(/\bCtrl\+/, mac ? '⌘' : 'Ctrl+').replace(/\bControl\b/, 'Ctrl');
