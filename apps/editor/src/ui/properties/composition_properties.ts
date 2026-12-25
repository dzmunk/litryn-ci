// Properties › Composition with nothing selected (LANGUAGE §6, TEXT_COMPOSITION "Settings and
// defaults"): the document style's composition, which the paragraph and line composers both
// take. Each field commits on Enter or leaving it (a choice when chosen), one Undo step each, and
// a refusal shows under the field that failed; a starting set writes several fields as one step.
// Right-click the section for Show in Source.
import { say } from '../../messages/say';
import { make } from '../kit/dom';
import { type KitField, type KitTextField, textField, typingIn } from '../kit/field';
import { contextMenu, menuButton } from '../kit/menu';
import { numberField } from '../kit/number_field';
import { panelSection } from '../kit/section';
import type { KitChoice } from '../kit/dropdown';
import { type KitSelectField, selectField } from '../kit/select_field';
import { sliderNumber } from '../kit/slider_number';
import { type UiContext, runCommand } from '../shell/context';
import {
    type CompositionFacts,
    type CompositionField,
    compositionFacts,
    editableComposition,
    sameComposition,
} from './composition_facts';
import { type Commit, committer, type Marked, refusal, showValue } from './field_commit';
import type { ReleaseLanguage } from '../../edits/languages';
import { ALIGNMENT_CHOICES, COMPOSER_CHOICES } from '../../edits/typography_units';
import { languageList } from './language_list';
import { amountsField } from './protrusion_amounts';

type Field = KitField<HTMLInputElement | KitChoice> & {
    value?: string;
    setChoices?: KitSelectField['setChoices'];
};
type Bound = { name: CompositionField; field: Field };

/** Hyphenation's choices; Auto is disabled where the language has no patterns. */
const HYPHENATION = [
    { value: '0', label: 'Off' },
    { value: '1', label: 'Auto' },
];
export const OFF_ON = (on: string) => [
    { value: '0', label: 'Off' },
    { value: '1', label: on },
];

/** One row of a range's three parts, labelled by the row. */
export function rangeRow(row: string, parts: Field[]) {
    const element = make('div', 'properties__range');
    for (const part of parts) part.element.classList.add('properties__part');
    element.append(make('span', 'properties__label', `${row} (%)`), ...parts.map((p) => p.element));
    return element;
}

/** A percentage part of a range, by the field it sets; its accessible name says which. */
type Part = {
    name: CompositionField;
    label: string;
    range: string;
    test: string;
    step: number;
};
export const PARTS: readonly Part[] = [
    {
        name: 'word-spacing.min',
        label: 'Min',
        range: 'Word spacing',
        test: 'typography.word-spacing-min',
        step: 1,
    },
    {
        name: 'word-spacing.desired',
        label: 'Desired',
        range: 'Word spacing',
        test: 'typography.word-spacing-desired',
        step: 1,
    },
    {
        name: 'word-spacing.max',
        label: 'Max',
        range: 'Word spacing',
        test: 'typography.word-spacing-max',
        step: 1,
    },
    {
        name: 'letter-spacing.min',
        label: 'Min',
        range: 'Letter spacing',
        test: 'typography.letter-spacing-min',
        step: 0.01,
    },
    {
        name: 'letter-spacing.desired',
        label: 'Desired',
        range: 'Letter spacing',
        test: 'typography.letter-spacing-desired',
        step: 0.01,
    },
    {
        name: 'letter-spacing.max',
        label: 'Max',
        range: 'Letter spacing',
        test: 'typography.letter-spacing-max',
        step: 0.01,
    },
    {
        name: 'glyph-scaling.min',
        label: 'Min',
        range: 'Glyph scaling',
        test: 'typography.glyph-scaling-min',
        step: 0.01,
    },
    {
        name: 'glyph-scaling.max',
        label: 'Max',
        range: 'Glyph scaling',
        test: 'typography.glyph-scaling-max',
        step: 0.01,
    },
];
/** A range part's field; `hook` holds its hook where another owner shows it. */
export function part(spec: Part, onCommit: (value: string) => void, hook: { test: string } = spec) {
    const field = numberField({
        label: spec.label,
        unit: '%',
        step: spec.step,
        test: hook.test,
        onCommit,
    });
    field.control.setAttribute('aria-label', `${spec.range} ${spec.label.toLowerCase()} (%)`);
    return field;
}

/** The language field, offering the release's languages with what each gives. */
function languageField(
    onCommit: (value: string) => void,
    languages: () => readonly ReleaseLanguage[],
) {
    const field = textField({
        label: 'Language',
        placeholder: 'en',
        test: 'typography.language',
        onCommit,
    });
    field.row.append(languageList(field.control, languages));
    return field;
}

/** The section's fields, each committing its value through `write`. */
function createFields(
    write: (name: CompositionField, field: Marked, value: string) => void,
    languages: () => readonly ReleaseLanguage[],
) {
    const bound: Bound[] = [];
    const add = <F extends Field>(
        name: CompositionField,
        create: (commit: (v: string) => void) => F,
    ) => {
        const field: F = create((value) => write(name, field, value));
        bound.push({ name, field });
        return field;
    };
    type Choice = { label: string; test: string; choices: { value: string; label: string }[] };
    const choice = (name: CompositionField, options: Choice) =>
        add(name, (onChange) => selectField({ ...options, onChange }));
    const composer = choice('composer', {
        label: 'Composer',
        test: 'typography.composer',
        choices: COMPOSER_CHOICES,
    });
    const align = choice('align', {
        label: 'Alignment',
        test: 'typography.alignment',
        choices: ALIGNMENT_CHOICES,
    });
    const language = add('language', (commit) => languageField(commit, languages));
    const hyphenate = choice('hyphenate', {
        label: 'Hyphenation',
        test: 'typography.hyphenation',
        choices: HYPHENATION,
    });
    return { bound, add, choice, align, language, hyphenate, composer };
}

/** The hyphen penalty's slider: a low penalty spaces better, a high one hyphenates less (100 is
 * justified text's default, 5 ragged text's; TEXT_COMPOSITION "Scoring"). */
export const HYPHEN_PENALTY_ENDS = { max: 1000, low: 'Better spacing', high: 'Fewer hyphens' };
/** The line penalty's slider: a low penalty spaces better, a high one sets fewer lines (10 is the
 * default). */
export const LINE_PENALTY_ENDS = { max: 1000, low: 'Better spacing', high: 'Fewer lines' };

/** The word, letter and glyph ranges, the optical edges with their protrusion amounts and the
 * line-breaking penalties. */
function createRanges(fields: ReturnType<typeof createFields>) {
    const { add, choice } = fields;
    const parts = (range: string) =>
        PARTS.filter((p) => p.range === range).map((p) => add(p.name, (c) => part(p, c)));
    const glyphDesired = make('output', 'properties__value');
    glyphDesired.dataset.test = 'typography.glyph-scaling-desired';
    glyphDesired.title = 'Desired glyph scaling is 100%';
    const [glyphMin, glyphMax] = parts('Glyph scaling');
    const glyph = rangeRow('Glyph scaling', [glyphMin!, glyphMax!]);
    glyphMin!.element.after(glyphDesired);
    const protrusion = choice('protrusion', {
        label: 'Optical margin alignment',
        test: 'typography.protrusion',
        choices: OFF_ON('On'),
    });
    // Its own hangs for the characters it lists, before the face's and microtype's.
    const amounts = add('protrusion-amounts', (onCommit) =>
        amountsField({ label: 'Protrusion amounts', test: 'typography.amounts', onCommit }),
    );
    const linePenalty = add('scoring.line-penalty', (onCommit) =>
        numberField({ label: 'Line penalty', step: 10, test: 'typography.line-penalty', onCommit }),
    );
    const hyphenPenalty = add('scoring.auto-hyphen-penalty', (onCommit) =>
        sliderNumber({
            label: 'Hyphen penalty',
            step: 10,
            test: 'typography.auto-hyphen-penalty',
            ...HYPHEN_PENALTY_ENDS,
            onCommit,
        }),
    );
    return {
        rows: [
            rangeRow('Word spacing', parts('Word spacing')),
            rangeRow('Letter spacing', parts('Letter spacing')),
            glyph,
            protrusion.element,
            amounts.element,
            linePenalty.element,
            hyphenPenalty.element,
        ],
        glyphDesired,
    };
}

/** The starting sets, and the line their refusal shows in. */
function presetMenu(ui: UiContext, shownDocument: () => string | null) {
    const error = make('p', 'properties__refusal');
    error.dataset.test = 'typography.action-error';
    error.setAttribute('role', 'alert');
    error.setAttribute('aria-atomic', 'true');
    const apply = (preset: number) => {
        const shown = shownDocument();
        if (!shown) return;
        error.textContent = '';
        void ui.commands.run('composition.preset', { preset, document: shown }).then((outcome) => {
            if (shownDocument() === shown && outcome.kind === 'refused')
                error.textContent = outcome.reason;
        });
    };
    const menu = menuButton({
        label: 'Starting Sets',
        test: 'composition.starting-sets',
        icon: 'chevron-down',
        variant: 'quiet',
        items: [
            { label: 'Book', test: 'typography.preset-book', onSelect: () => apply(1) },
            {
                label: 'Glyph Scaling and Letter Spacing',
                test: 'typography.preset-glyph-scaling',
                onSelect: () => apply(2),
            },
            {
                label: 'Optical Edges',
                test: 'typography.preset-optical-edges',
                onSelect: () => apply(3),
            },
            'separator',
            {
                label: 'Remove Composition',
                test: 'typography.preset-none',
                onSelect: () => apply(0),
            },
        ],
    });
    return { menu, error };
}

/** The section's status lines: a refused reading, and what this editor lacks. While the
 * composition is read the fields stand disabled, except the one typed in: the status bar shows
 * the update. */
function statusLines() {
    const refused = make('p', 'properties__refusal');
    refused.dataset.test = 'typography.error';
    refused.setAttribute('role', 'alert');
    const availability = make('p', 'properties__note');
    availability.dataset.test = 'typography.availability';
    return { refused, availability };
}

/** Writes the facts into the section; a field being edited keeps what is typed. */
function show(
    view: { bound: Bound[]; lines: ReturnType<typeof statusLines>; glyphDesired: HTMLElement },
    hyphenate: KitSelectField,
    facts: CompositionFacts | null,
) {
    const { refused, availability } = view.lines;
    refused.textContent = facts?.refused ?? '';
    refused.hidden = !facts?.refused;
    for (const { name, field } of view.bound) {
        field.setDisabled(!editableComposition(facts, name));
        const value = facts?.values[name] ?? '';
        if (field.value !== undefined) showValue(field as KitTextField, value);
        else if (!typingIn(field.control)) field.control.value = value;
    }
    view.glyphDesired.textContent = facts?.glyphDesired ? `${facts.glyphDesired}%` : '';
    const none = !!facts && !facts.hyphenation;
    hyphenate.setChoices(
        HYPHENATION.map((c) =>
            c.value === '1' && none
                ? { ...c, disabled: true, reason: say('properties.no-auto-hyphenation') }
                : c,
        ),
    );
    const missing = !facts?.refused && facts && !facts.optimizer;
    availability.textContent = missing ? say('properties.no-paragraph-composer') : '';
    availability.hidden = !missing;
}

interface CompositionProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

/** Commits a field through `composition.set` for the document shown; the refusal line names
 * the field it stands under. */
function fieldWriter(ui: UiContext, line: HTMLElement, shown: () => CompositionFacts | null) {
    const commit: Commit = committer(ui);
    const lineOf = refusal(line);
    const write = (name: CompositionField, field: Marked, value: string) => {
        const facts = shown();
        if (!facts) return;
        const error = {
            ...lineOf,
            show: (marked: Marked, text: string) => {
                line.dataset.testKey = name;
                lineOf.show(marked, text);
            },
        };
        commit(field, 'composition.set', { field: name, value, document: facts.document }, error);
    };
    return { write, clear: lineOf.clear };
}

export function createCompositionProperties(ui: UiContext): CompositionProperties {
    const root = make('div', 'properties');
    const section = panelSection({ title: 'Composition', test: 'composition.form' });
    let facts: CompositionFacts | null = null;
    const line = make('p');
    line.dataset.test = 'typography.setting-error';
    const writer = fieldWriter(ui, line, () => facts);
    const fields = createFields(writer.write, () => ui.store.get().session.languages);
    const ranges = createRanges(fields);
    const presets = presetMenu(ui, () => facts?.document ?? null);
    const lines = statusLines();
    section.body.append(
        lines.refused,
        fields.align.element,
        fields.composer.element,
        fields.language.element,
        fields.hyphenate.element,
        ...ranges.rows,
        line,
        presets.menu,
        presets.error,
        lines.availability,
    );
    contextMenu(section, 'Composition', () => [
        {
            label: 'Show in Source',
            test: 'composition.show-source',
            onSelect: () => runCommand(ui, 'composition.show-source'),
        },
    ]);
    root.append(section);
    const view = { bound: fields.bound, lines, glyphDesired: ranges.glyphDesired };
    const unwatch = [
        ui.store.watch(
            compositionFacts,
            (next) => {
                // The field being typed in, and a starting set, commit while the next is read.
                facts = next ?? facts;
                section.dataset.revision = next?.key ?? '';
                show(view, fields.hyphenate, next);
            },
            sameComposition,
        ),
        // Another document's refusals are not this one's.
        ui.store.watch(
            (s) => s.session.document,
            () => {
                for (const { field } of fields.bound) writer.clear(field);
                presets.error.textContent = '';
            },
        ),
    ];
    return { root, destroy: () => unwatch.forEach((stop) => stop()) };
}
