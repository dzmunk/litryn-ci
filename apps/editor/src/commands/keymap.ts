// Keys to commands (docs/EDITOR_APP.md, "The typed command and event flow"; the
// keyboard map of the workspace design): letters match `event.key` (with `event.code` on a
// layout whose letters are not Latin), digits, Equal, brackets and backquote match `event.code`, other
// punctuation matches the character the layout prints. A Ctrl+Alt chord that types an AltGr
// character is typed, not taken, and nothing is taken during a composition.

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

export function parseChord(spelled: string): Chord {
    const parts = spelled.split('+');
    const name = parts.pop()!;
    const has = (m: string) => parts.includes(m);
    const known = parts.every((m) => ['Ctrl', 'Control', 'Alt', 'Shift'].includes(m));
    if (!name || !known) throw Error(`Not a key binding: ${spelled}`);
    const letter = /^[A-Z]$/.test(name);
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
        key: letter ? name.toLowerCase() : name,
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
    // Shift moves to the very front or back. On US keyboards it prints a brace.
    if (chord.key === '[' || chord.key === ']') {
        const left = chord.key === '[';
        return (
            event.shiftKey === chord.shift &&
            (event.code === (left ? 'BracketLeft' : 'BracketRight') ||
                event.key === chord.key ||
                (chord.shift && event.key === (left ? '{' : '}')))
        );
    }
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

/** The command a key event runs in a context, or null. */
export function resolveKey(bindings: readonly Binding[], event: KeyEventLike, context: KeyContext) {
    if (isComposing(event)) return null;
    for (const binding of bindings)
        if (admits(binding.scope, context) && matchesChord(parseChord(binding.keys), event))
            return binding.id;
    return null;
}

/** A binding as menus, tooltips and the shortcut list show it: Ctrl, or ⌘ on macOS, where
 * `Control` stays the Control key. */
export const keyLabel = (spelled: string, mac = false) =>
    spelled.replace(/\bCtrl\+/, mac ? '⌘' : 'Ctrl+').replace(/\bControl\b/, 'Ctrl');
