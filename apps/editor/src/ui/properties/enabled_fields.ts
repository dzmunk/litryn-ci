// The Enabled switches in the headers of Properties for text's sections for an effect that is on
// or off (the workspace design's Properties): Hyphenation's is the paragraph's `hyphenate`, a field
// with its own provenance mark beside the switch; Drop cap's says whether the paragraph's first
// letters drop, turning it on writes three lines and off removes what the paragraph writes.
import type { Marked } from './field_commit';
import type { KitField } from '../kit/field';
import type { KitSection } from '../kit/section';
import { writeDisabled } from '../kit/steady';
import { type Bound, type FieldActions, binder } from './paragraph_fields';
import type { ParagraphFacts } from './paragraph_facts';

/** The lines a drop cap turned on takes, as InDesign's and Word's first choice. */
const DROP_CAP_LINES = '3';

/** The section's switch as a field: its value is the composition field's 0 or 1, empty while
 * nothing writes it (hyphenation is on by default, LANGUAGE §6). */
function switchField(section: KitSection, commit: (value: string) => void) {
    const control = section.enabled!;
    const row = control.parentElement!;
    let value = '';
    control.addEventListener('click', () => commit(control.checked === true ? '1' : '0'));
    const field = {
        element: row,
        control,
        label: row.querySelector('label') ?? row,
        row,
        get value() {
            return value;
        },
        set value(next: string) {
            value = next;
            control.checked = next !== '0' && next !== 'false';
        },
        setDisabled: (disabled: boolean) => writeDisabled(control, disabled),
        setMixed: (mixed: boolean) => void (mixed && (control.checked = 'mixed')),
        setError: () => {},
        setLoading: () => {},
    };
    return field as unknown as KitField<HTMLInputElement> & { value: string };
}

/** Hyphenation's Enabled switch, bound as the `hyphenate` field. */
export function hyphenationSwitch(section: KitSection, actions: FieldActions, bound: Bound[]) {
    binder(actions, bound)('hyphenate', 'Hyphenation', (commit) => switchField(section, commit));
}

/** Drop cap's Enabled switch, which follows the `drop-cap` field: it returns what shows it. */
export function dropCapSwitch(section: KitSection, actions: FieldActions, bound: Bound[]) {
    const control = section.enabled!;
    const lines = () => bound.find((b) => b.name === 'drop-cap')!;
    control.addEventListener('click', () => {
        const { field } = lines();
        if (control.checked === true) actions.write('drop-cap', field, DROP_CAP_LINES);
        else actions.reset('drop-cap', field);
    });
    return (facts: ParagraphFacts | null) => {
        writeDisabled(control, !facts || !!facts.blocked);
        control.checked = facts?.mixed.has('drop-cap' as never)
            ? 'mixed'
            : !!facts?.values['drop-cap'];
    };
}

/** The box's paints are one change. Keep the last reading until the document
 * confirms the change so a refusal cannot leave the switch in the wrong state. */
export function boxSwitch(section: KitSection, commit: (field: Marked, on: boolean) => void) {
    const control = section.enabled!;
    const marked = { element: control.parentElement!, control };
    let painted: boolean | undefined;
    control.addEventListener('click', () => {
        if (painted === undefined) return;
        control.checked = painted;
        commit(marked, !painted);
    });
    return (facts: ParagraphFacts | null) => {
        painted = facts?.boxPainted;
        writeDisabled(control, painted === undefined || !!facts?.blocked);
        control.checked = painted ?? 'mixed';
    };
}
