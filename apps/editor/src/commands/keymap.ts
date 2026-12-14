// Keys to commands (docs/EDITOR_APP.md, "The typed command and event flow"; the
// keyboard map of the workspace design): letters match `event.key` (with `event.code` on a
// layout whose letters are not Latin), digits and the backquote key match `event.code`, other
// punctuation matches the character the layout prints. A Ctrl+Alt chord that types an AltGr
// character is typed, not taken, and nothing is taken during a composition.

/** Where a key was pressed: text (the page or the source pane, or no field), a form field, or
 * an object selection without a caret. */
export type KeyContext = 'text' | 'field' | 'object';
/** Where a binding applies: everywhere, in text, or on an object selection. */
export type Scope = 'application' | 'text' | 'object';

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
    scope === 'application' || (scope === 'text' ? context === 'text' : context === 'object');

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
