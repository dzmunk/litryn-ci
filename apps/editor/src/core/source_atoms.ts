// Bytes no text holds, shown in Source as what they are (EDITOR_APP "Source projection"): each atom
// of the projection, a unit the worker shows as U+FFFD, and each run of control characters, which
// are units that draw nothing, is drawn as a box of its bytes in hexadecimal, one caret stop,
// deleted whole. A genuine U+FFFD stays a character. Only the visible lines are drawn. Until the
// next acknowledgement gives the atoms again, the acknowledged ones are carried through the edits
// made since: one an edit replaced is gone.
import {
    type ChangeSet,
    type EditorState,
    type Extension,
    type Range,
    StateEffect,
    StateField,
} from '@codemirror/state';
import {
    Decoration,
    type DecorationSet,
    EditorView,
    ViewPlugin,
    type ViewUpdate,
    WidgetType,
} from '@codemirror/view';
import { say } from '../messages/say';

/** The acknowledged source's atoms, three numbers each (unit, first byte, length), with a reader of
 * its bytes. */
export interface SourceAtoms {
    readonly atoms: readonly number[];
    bytes(from: number, length: number): Uint8Array;
}

/** Gives the atoms of the source the view now shows. */
export const atomsUpdate = StateEffect.define<SourceAtoms>();

/** The acknowledged atoms and the edits made since, none once acknowledged. */
interface Held {
    given: SourceAtoms;
    since: ChangeSet | null;
}

const none: SourceAtoms = { atoms: [], bytes: () => new Uint8Array() };

const atomsField = StateField.define<Held>({
    create: () => ({ given: none, since: null }),
    update(value, transaction) {
        for (const effect of transaction.effects)
            if (effect.is(atomsUpdate)) return { given: effect.value, since: null };
        if (!transaction.docChanged || !value.given.atoms.length) return value;
        const since = value.since ? value.since.compose(transaction.changes) : transaction.changes;
        return { given: value.given, since };
    },
});

/** The first atom at or after `unit`: a binary search of the units. */
function firstAtOrAfter(atoms: readonly number[], unit: number) {
    let lo = 0,
        hi = atoms.length / 3;
    while (lo < hi) {
        const mid = (lo + hi) >> 1;
        if (atoms[3 * mid] < unit) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/** The atoms on units [from, to) of the view's text, three numbers each (unit, then first byte
 * and length in the acknowledged source), in order. */
export function atomsIn(state: EditorState, from: number, to: number): number[] {
    const { given, since } = state.field(atomsField);
    const { atoms } = given;
    const out: number[] = [];
    if (!atoms.length) return out;
    // The acknowledged units the range covers, then each carried to where it stands now unless
    // an edit since deleted or replaced it.
    const back = since?.invertedDesc;
    const start = back ? back.mapPos(from, -1) : from,
        end = back ? back.mapPos(to, 1) : to;
    const cut: number[] = [];
    since?.iterChangedRanges((fromA, toA) => {
        if (toA > fromA && toA > start && fromA < end) cut.push(fromA, toA);
    }, true);
    let j = 0;
    for (let i = firstAtOrAfter(atoms, start); 3 * i < atoms.length && atoms[3 * i] < end; i++) {
        let unit = atoms[3 * i];
        if (since) {
            while (j < cut.length && cut[j + 1] <= unit) j += 2;
            if (j < cut.length && cut[j] <= unit) continue;
            unit = since.mapPos(unit, 1);
        }
        if (unit >= from && unit < to) out.push(unit, atoms[3 * i + 1], atoms[3 * i + 2]);
    }
    return out;
}

/** At most this many bytes of a run are spelled in its box; its label says how many more. */
const SPELLED = 4;

const hex = (bytes: Uint8Array) =>
    Array.from(bytes, (b) => b.toString(16).toUpperCase().padStart(2, '0')).join(' ');

class AtomBox extends WidgetType {
    constructor(
        readonly spelled: string,
        readonly more: number,
    ) {
        super();
    }
    override eq(other: AtomBox) {
        return other.spelled === this.spelled && other.more === this.more;
    }
    toDOM() {
        const box = document.createElement('span');
        box.className = 'cm-atom';
        const shown = this.more ? `${this.spelled} … +${this.more}` : this.spelled;
        box.textContent = shown;
        box.setAttribute('role', 'img');
        box.setAttribute(
            'aria-label',
            say(this.spelled.includes(' ') || this.more ? 'input.atom-bytes' : 'input.atom-byte', {
                bytes: shown,
            }),
        );
        box.dataset.tooltip = say('input.atom-kept');
        return box;
    }
    override ignoreEvent() {
        return false;
    }
}

/** A run of the control characters that are not text (LANGUAGE "Problems and their stand-ins"); NUL
 * is an atom of the projection. */
const controls = /[\u0001-\u0008\u000b\u000c\u000e-\u001f\u007f-\u0084\u0086-\u009f]+/g;

const encoder = new TextEncoder();

function boxes(view: EditorView): DecorationSet {
    const { given } = view.state.field(atomsField);
    const ranges: Range<Decoration>[] = [];
    const box = (from: number, to: number, size: number, bytes: (count: number) => Uint8Array) => {
        const spelled = Math.min(size, SPELLED);
        const widget = new AtomBox(hex(bytes(spelled)), size - spelled);
        ranges.push(Decoration.replace({ widget }).range(from, to));
    };
    for (const { from, to } of view.visibleRanges) {
        const atoms = atomsIn(view.state, from, to);
        for (let i = 0; i < atoms.length; i += 3)
            box(atoms[i], atoms[i] + 1, atoms[i + 2], (count) => given.bytes(atoms[i + 1], count));
        for (const run of view.state.sliceDoc(from, to).matchAll(controls)) {
            const start = from + run.index,
                bytes = encoder.encode(run[0]);
            box(start, start + run[0].length, bytes.length, (count) => bytes.subarray(0, count));
        }
    }
    return Decoration.set(ranges, true);
}

const atomBoxes = ViewPlugin.fromClass(
    class {
        decorations: DecorationSet;
        constructor(view: EditorView) {
            this.decorations = boxes(view);
        }
        update(update: ViewUpdate) {
            if (
                update.docChanged ||
                update.viewportChanged ||
                update.state.field(atomsField) !== update.startState.field(atomsField)
            )
                this.decorations = boxes(update.view);
        }
    },
    {
        decorations: (plugin) => plugin.decorations,
        provide: (plugin) =>
            EditorView.atomicRanges.of(
                (view) => view.plugin(plugin)?.decorations ?? Decoration.none,
            ),
    },
);

export const sourceAtoms: Extension = [atomsField, atomBoxes];
