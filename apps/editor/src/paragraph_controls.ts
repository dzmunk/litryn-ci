import { $ } from './dom';
import { writeField } from './form_draft';
import { styleLabel, unnamedStyle } from './styles';
import type { EditorPorts } from './editor_ports';
import {
    compositionIndex,
    type CompositionField,
    type CompositionState,
    type PublishingState,
} from './protocol';
import {
    isRangePart,
    RANGE_PARTS,
    rangeEntry,
    rangeHelp,
    type RangePart,
} from './typography_units';
type Ports = Pick<
    EditorPorts,
    | 'current'
    | 'frame'
    | 'upToDate'
    | 'busy'
    | 'querying'
    | 'pending'
    | 'sourceComposition'
    | 'continuation'
    | 'queryTypography'
    | 'changePublishing'
>;
const suppliers = [
    'Engine default',
    'Document default',
    'Story style',
    'Paragraph style',
    'Local override',
];
// Field kinds select the control: a justification range's part is its exact source Ratio, checked
// against the part's unit and range (typography_units).
type Kind = 'choice' | 'toggle' | 'range' | 'integer';
const fields: [CompositionField, string, Kind, number][] = [
    ['objective', 'Objective', 'choice', 2],
    ['word-spacing.min', 'Word spacing minimum (%)', 'range', 0],
    ['word-spacing.desired', 'Word spacing desired (%)', 'range', 0],
    ['word-spacing.max', 'Word spacing maximum (%)', 'range', 0],
    ['letter-spacing.min', 'Letter spacing minimum (%)', 'range', 0],
    ['letter-spacing.desired', 'Letter spacing desired (%)', 'range', 0],
    ['letter-spacing.max', 'Letter spacing maximum (%)', 'range', 0],
    ['glyph-scaling.min', 'Glyph scaling minimum (%)', 'range', 0],
    ['glyph-scaling.max', 'Glyph scaling maximum (%)', 'range', 0],
    ['protrusion', 'Optical margin alignment', 'toggle', 1],
    ...(
        [
            ['scoring.line-penalty', 'Line penalty'],
            ['scoring.auto-hyphen-penalty', 'Automatic hyphen penalty'],
        ] as [CompositionField, string][]
    ).map(([name, label]): [CompositionField, string, Kind, number] => [
        name,
        label,
        'integer',
        1000000,
    ]),
];
const scoring = compositionIndex('scoring.line-penalty');
const kind = (f: CompositionField) => fields.find((r) => r[0] === f)?.[2] ?? 'integer';
/** A range part's state: its record's three values, by field. */
const rangeOf = (s: CompositionState, f: RangePart) =>
    f.startsWith('word-spacing.')
        ? s.wordSpacing
        : f.startsWith('glyph-scaling.')
          ? s.glyphScaling
          : s.letterSpacing;
/** Exact native value as displayed text; never rounded. */
const value = (s: CompositionState, f: CompositionField): string => {
    const i = compositionIndex(f);
    if (i >= scoring) return String(s.scoring[i - scoring]);
    if (isRangePart(f))
        return rangeOf(s, f)[
            f.endsWith('.min') ? 'min' : f.endsWith('.desired') ? 'desired' : 'max'
        ].slice(0, -1);
    switch (f) {
        case 'objective':
            return String(s.objective);
        case 'align':
            return String(s.alignment);
        case 'hyphenate':
            return String(Number(s.hyphenation));
        case 'protrusion':
            return s.protrusion ? 'On' : 'Off';
        default:
            return '';
    }
};
export function createParagraphControls(ports: Ports) {
    const controls = $<HTMLFieldSetElement>('paragraph-controls'),
        styles = $<HTMLSelectElement>('paragraph-style'),
        scope = $<HTMLSelectElement>('advanced-typography-scope'),
        field = $<HTMLSelectElement>('advanced-typography-field'),
        numeric = $<HTMLInputElement>('advanced-typography-value'),
        objective = $<HTMLSelectElement>('advanced-typography-objective'),
        toggle = $<HTMLSelectElement>('advanced-typography-toggle'),
        advanced = $<HTMLFieldSetElement>('advanced-typography-controls');
    let graph: PublishingState | null = null,
        selected: CompositionState | null = null,
        advancedState: CompositionState | null = null,
        selectedKey = '',
        advancedKey = '',
        desired = '',
        wanted = '',
        reading = false,
        readingAdvanced = false;
    const option = (select: HTMLSelectElement, v: string, label: string) => {
        const o = document.createElement('option');
        o.value = v;
        o.textContent = label;
        select.append(o);
    };
    for (const [id, label] of fields) option(field, id, label);
    const idle = () =>
        !ports.busy &&
        !ports.querying &&
        !ports.pending.length &&
        !ports.sourceComposition &&
        !ports.continuation.active &&
        !ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent;
    const target = () => {
        const p = ports.frame.contentWindow?.litrynPreview;
        return ports.upToDate() && p ? (p.commandSelection?.(p.publication) ?? null) : null;
    };
    const sourceKey = () =>
        ports.current ? `${ports.current.document}:${ports.current.revision}` : '';
    const selectionKey = () => {
        const t = target();
        return t ? `${sourceKey()}:${t.join(':')}` : '';
    };
    const bit = (f: CompositionField) => 1 << compositionIndex(f);
    const supplier = (s: CompositionState, f: CompositionField) =>
        s.scopeMixed & bit(f) ? 'Mixed suppliers' : suppliers[s.scopes[compositionIndex(f)]];
    function showSelected() {
        const usable = !!selected && selectedKey === selectionKey() && idle();
        controls.disabled = !usable;
        if (!usable) return;
        const s = selected!;
        controls.disabled = s.paragraphs !== 1;
        $('paragraph-current').textContent =
            `${s.paragraphs === 1 ? 'Current paragraph' : `${s.paragraphs} paragraphs`} · ${s.styleMixed ? 'Mixed styles' : s.style ? (graph?.styles[s.style - 1]?.id ?? 'Named style') : 'Story defaults'}`;
        /* A choice not yet applied survives a render of the same paragraph (form_draft.ts). */
        const owner = String(selectedKey);
        writeField(
            styles,
            owner,
            s.style && !s.styleMixed ? (graph?.styles[s.style - 1]?.id ?? '') : '',
        );
        for (const f of ['align', 'hyphenate'] as const) {
            writeField(
                $<HTMLSelectElement>(`paragraph-field-${compositionIndex(f)}`),
                owner,
                s.mixed & bit(f) ? 'mixed' : value(s, f),
            );
            $(`paragraph-supplier-${compositionIndex(f)}`).textContent = supplier(s, f);
            $<HTMLButtonElement>(`paragraph-reset-${compositionIndex(f)}`).disabled =
                controls.disabled || s.scopes[compositionIndex(f)] !== 4;
        }
        if (s.paragraphs !== 1)
            $('paragraph-current').textContent += ' · Select one paragraph to edit local values.';
    }
    function showAdvanced(update = true) {
        const f = field.value as CompositionField,
            k = kind(f),
            s = advancedState;
        advanced.disabled =
            !wanted ||
            !s ||
            advancedKey !== wanted ||
            !idle() ||
            (scope.value === '' && s.paragraphs !== 1);
        numeric.hidden = k === 'choice' || k === 'toggle';
        objective.hidden = k !== 'choice';
        toggle.hidden = k !== 'toggle';
        numeric.step = k === 'range' ? 'any' : '1';
        numeric.min = isRangePart(f) ? String(RANGE_PARTS[f].low) : '0';
        numeric.max = isRangePart(f)
            ? String(RANGE_PARTS[f].high)
            : String(fields.find((r) => r[0] === f)?.[3] ?? 1000000);
        if (!wanted) {
            $('advanced-typography-current').textContent =
                'Select a current editable paragraph, or choose a shared style. Source and Undo remain available.';
            return;
        }
        if (!update || !s || advancedKey !== wanted) return;
        // A range part shows its record's other two parts beside it.
        const range = isRangePart(f) ? rangeOf(s, f) : null;
        const shown = range
            ? `${value(s, f)}% (min ${range.min}, desired ${range.desired}, max ${range.max})`
            : value(s, f);
        $('advanced-typography-current').textContent =
            s.mixed & bit(f) ? 'Mixed values' : `${supplier(s, f)} · ${shown}`;
        if (s.outcome)
            $('advanced-typography-current').textContent =
                'Invalid typography settings. Change a local value, inherit it, or repair Source.';
        if (!s.outcome && scope.value) {
            $('advanced-typography-current').textContent =
                `${s.specified & bit(f) ? 'Set by this shared style' : 'Inherited · ' + supplier(s, f)} · ${shown}`;
        }
        $<HTMLButtonElement>('advanced-typography-reset').disabled =
            advanced.disabled || !(s.specified & bit(f));
        const owner = `${String(advancedKey)}:${f}`;
        writeField(numeric, owner, k === 'range' || k === 'integer' ? value(s, f) : '');
        writeField(objective, owner, String(s.objective));
        writeField(toggle, owner, value(s, f) === 'On' ? '1' : '0');
        const warning = $('advanced-typography-warning');
        warning.hidden = f !== 'objective' && f !== 'protrusion' && !isRangePart(f);
        warning.textContent =
            f === 'objective'
                ? 'Score-only can select overfull lines and requires Justify. Fit-first prioritizes positive overflow before demerits; it does not guarantee fit.'
                : f === 'protrusion'
                  ? 'Optical margin alignment uses the fixed Latin edge table; other scripts and edges receive no protrusion.'
                  : f.startsWith('word-spacing.')
                    ? 'Every line takes the desired value; justified lines then adjust between min and max. Each part merges by name, and min <= desired <= max must hold.'
                    : f.startsWith('letter-spacing.')
                      ? 'Every line takes the desired value between proved compatible Latin left-to-right clusters; justified lines then adjust between min and max. Other scripts are not adjusted. Each part merges by name, and min <= desired <= max must hold.'
                      : 'Justified lines scale proved compatible Latin left-to-right clusters between min and max; desired glyph scaling other than 100% is not available yet. Each part merges by name, and min <= desired <= max must hold.';
    }
    async function readSelected() {
        const t = target(),
            key = selectionKey(),
            current = ports.current;
        desired = key;
        if (!key || !t || !current || !idle() || reading || selectedKey === key) return;
        reading = true;
        try {
            const r = await ports.queryTypography(
                { target: [...t] },
                current.document,
                current.revision,
            );
            if (key !== selectionKey() || key !== desired) return;
            if (r.status || !r.composition) throw Error('Current paragraph settings unavailable.');
            selected = r.composition;
            selectedKey = key;
            showSelected();
        } catch (e) {
            if (key === selectionKey()) {
                selectedKey = key;
                selected = null;
                $('paragraph-current').textContent = String(e);
            }
        } finally {
            reading = false;
        }
    }
    async function readAdvanced() {
        if (!$<HTMLDialogElement>('styles-dialog').open) return;
        const current = ports.current,
            t = target();
        wanted = scope.value ? `${sourceKey()}:style:${scope.value}` : selectionKey();
        showAdvanced(false);
        if (!current || !wanted || !idle() || readingAdvanced || advancedKey === wanted) return;
        const key = wanted;
        readingAdvanced = true;
        try {
            if (!scope.value && !t) throw Error('Select a current paragraph.');
            const r = await ports.queryTypography(
                scope.value ? { style: scope.value } : { target: [...t!] },
                current.document,
                current.revision,
            );
            if (key !== wanted || sourceKey() !== `${current.document}:${current.revision}`) return;
            if (r.status || !r.composition)
                throw Error('Typography settings unavailable for this scope.');
            advancedState = r.composition;
            advancedKey = key;
            showAdvanced();
        } catch (e) {
            if (key === wanted) {
                advancedKey = key;
                advancedState = null;
                $('advanced-typography-current').textContent = String(e);
            }
        } finally {
            readingAdvanced = false;
        }
    }
    const feedbackAttempts: Record<string, number> = {};
    let feedbackDocument: string | undefined;
    function feedback(id: string) {
        const document = ports.current?.document,
            attempt = (feedbackAttempts[id] ?? 0) + 1;
        feedbackAttempts[id] = attempt;
        $(id).textContent = '';
        return (message: string) => {
            if (document === ports.current?.document && feedbackAttempts[id] === attempt)
                $(id).textContent = message;
        };
    }
    async function mutate(
        f: CompositionField,
        inherit: boolean,
        v: number | string,
        advancedEdit = false,
    ) {
        const current = ports.current,
            t = target(),
            shared = advancedEdit && !!scope.value,
            report = feedback(advancedEdit ? 'advanced-typography-error' : 'paragraph-error');
        try {
            if (!current || !idle() || (!shared && !t))
                throw Error('Wait for current text and finish pending input.');
            await ports.changePublishing(
                shared
                    ? {
                          kind: 'style-composition',
                          style: scope.value,
                          field: f,
                          inherit,
                          ...(!inherit ? { value: v } : {}),
                      }
                    : {
                          kind: 'paragraph-composition',
                          target: [...t!],
                          field: f,
                          inherit,
                          ...(!inherit ? { value: v } : {}),
                      },
                current.document,
                current.revision,
            );
            selectedKey = advancedKey = '';
        } catch (e) {
            report(String(e));
        }
    }
    for (const f of ['align', 'hyphenate'] as const) {
        $(`paragraph-field-${compositionIndex(f)}`).addEventListener(
            'change',
            () =>
                void mutate(
                    f,
                    false,
                    Number($<HTMLSelectElement>(`paragraph-field-${compositionIndex(f)}`).value),
                ),
        );
        $(`paragraph-reset-${compositionIndex(f)}`).addEventListener(
            'click',
            () => void mutate(f, true, 0),
        );
    }
    styles.addEventListener(
        'change',
        () =>
            void (async () => {
                const current = ports.current,
                    t = target(),
                    report = feedback('paragraph-error');
                try {
                    if (!current || !t || !styles.value || !idle())
                        throw Error('Choose a declared style for the current paragraph.');
                    await ports.changePublishing(
                        { kind: 'paragraph-style', style: styles.value, target: [...t] },
                        current.document,
                        current.revision,
                    );
                    selectedKey = advancedKey = '';
                } catch (e) {
                    report(String(e));
                }
            })(),
    );
    $('advanced-typography-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const f = field.value as CompositionField,
            k = kind(f),
            inherit = (event as SubmitEvent).submitter?.id === 'advanced-typography-reset',
            maximum = fields.find((r) => r[0] === f)?.[3] ?? 1000000,
            v =
                k === 'choice'
                    ? Number(objective.value)
                    : k === 'toggle'
                      ? Number(toggle.value)
                      : isRangePart(f)
                        ? rangeEntry(numeric.value, f)
                        : /^\d+$/.test(numeric.value.trim()) && Number(numeric.value) <= maximum
                          ? Number(numeric.value)
                          : null;
        if (!inherit && v === null) {
            $('advanced-typography-error').textContent = isRangePart(f)
                ? `Enter a percentage from ${rangeHelp(f)}${f.startsWith('word-spacing.') ? ', whole' : f.startsWith('glyph-scaling.') ? ' with at most four decimal places' : ' with at most two decimal places'}.`
                : 'Enter an exact integer within the displayed range.';
            return;
        }
        void mutate(f, inherit, v ?? 0, true);
    });
    $('style-preset-form').addEventListener('submit', (event) => {
        event.preventDefault();
        void (async () => {
            const current = ports.current;
            const report = feedback('style-preset-error');
            try {
                if (!current || !idle())
                    throw Error('Finish pending input before creating a style.');
                const style = $<HTMLInputElement>('style-preset-name').value,
                    preset = Number($<HTMLSelectElement>('style-preset-recipe').value);
                await ports.changePublishing(
                    { kind: 'style-preset', style, preset },
                    current.document,
                    current.revision,
                );
                report(`Created ${style}. Apply it to a paragraph or story, or edit its values.`);
            } catch (e) {
                report(String(e));
            }
        })();
    });
    field.addEventListener('change', () => showAdvanced());
    scope.addEventListener('change', () => {
        advancedKey = '';
        void readAdvanced();
    });
    $('paragraph-advanced').addEventListener('click', () => {
        scope.value = '';
        $('styles-open').click();
        void readAdvanced();
    });
    return {
        sync(next: PublishingState | null, objects: boolean) {
            if (feedbackDocument !== ports.current?.document) {
                feedbackDocument = ports.current?.document;
                selected = advancedState = null;
                selectedKey = advancedKey = desired = wanted = '';
                for (const id of [
                    'paragraph-error',
                    'advanced-typography-error',
                    'style-preset-error',
                ]) {
                    feedbackAttempts[id] = (feedbackAttempts[id] ?? 0) + 1;
                    $(id).textContent = '';
                }
            }
            if (graph !== next) {
                graph = next;
                const prior = scope.value,
                    paragraph = styles.value;
                scope.replaceChildren();
                styles.replaceChildren();
                option(scope, '', 'This paragraph only: local override');
                option(styles, '', 'Choose paragraph style…');
                for (const s of graph?.styles ?? []) {
                    option(scope, s.id, `Shared style, every paragraph using it: ${styleLabel(s)}`);
                    // A paragraph applies a style by name; a `for:` style with none applies itself.
                    if (!unnamedStyle(s.id)) option(styles, s.id, s.id);
                }
                if (!prior || graph?.styles.some((style) => style.id === prior))
                    scope.value = prior;
                styles.value = paragraph;
            }
            if (objects || !target()) {
                controls.disabled = true;
                if (objects || ports.upToDate())
                    $('paragraph-current').textContent = 'Place the caret in native text.';
            } else {
                showSelected();
                void readSelected();
            }
            void readAdvanced();
        },
    };
}
