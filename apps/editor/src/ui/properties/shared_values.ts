// The publishing graph's shared definitions and fields. Keep an unchanged definition's
// live input in place through a background read, including its draft, selection and focus, and a
// field's row while its binding is listed (`keyedRows`).
import type { PublishingChange, PublishingState } from '../../protocol';
import './shared_values.css';
import { paintOf } from '../../edits/paint_values';
import { say } from '../../messages/say';
import { make, setHidden } from '../kit/dom';
import { keyedRows } from '../kit/steady';
import { tooltip } from '../kit/tooltip';
import { readablePaint } from '../kit/readable_paint';

type Value = PublishingState['values'][number];
type Apply = (change: PublishingChange) => void;

function summary(v: Value) {
    const label = make(
        'label',
        undefined,
        `${v.id} = ${readablePaint(v.spelled)} · ${v.readers} ${v.readers === 1 ? 'reader' : 'readers'}`,
    );
    const paint = paintOf(v.spelled);
    if (paint) {
        const chip = make('span', 'shared-values__swatch');
        chip.dataset.test = 'shared-value.swatch';
        chip.setAttribute('aria-hidden', 'true');
        chip.style.background = paint;
        label.prepend(chip);
    }
    return label;
}

function definition(v: Value, apply: Apply) {
    const row = make('li');
    row.dataset.test = 'shared-value.row';
    row.dataset.sharedValue = v.id;
    row.append(summary(v));
    if (!v.expression) {
        row.append(
            make(
                'span',
                undefined,
                say(v.length ? 'publishing.edit-in-source' : 'publishing.edit-in-library'),
            ),
        );
        return row;
    }
    const input = make('input');
    input.maxLength = 512;
    input.setAttribute('aria-label', `Definition of ${v.id}`);
    input.value = v.expression;
    const button = make('button', undefined, 'Change for all readers');
    button.type = 'button';
    button.addEventListener('click', () => {
        if (row.isConnected && input.value !== v.expression)
            apply({ kind: 'value-set', value: v.id, expression: input.value });
    });
    row.append(input, button);
    return row;
}

/** A field of the selected object that reads a shared value, as its row shows it and its
 * Use fixed value writes it. */
type Read = {
    document: string;
    owner: string;
    field: string;
    name: string;
    spelled: string;
    start: number;
};

function readRow(read: Read, apply: Apply) {
    const row = make('li');
    row.dataset.relationshipField = read.field;
    const fix = make('button', undefined, 'Use fixed value');
    fix.type = 'button';
    tooltip(
        fix,
        `Replace this field's expression with ${read.spelled}. Other readers keep the shared value.`,
    );
    fix.addEventListener('click', () => {
        if (row.isConnected) apply({ kind: 'value-fix', starts: [read.start] });
    });
    row.append(make('span', undefined, `${read.field} reads ${read.name} = ${read.spelled}`), fix);
    return row;
}

function sharedValues(list: HTMLElement, fields: HTMLElement, heading: HTMLElement) {
    let owner = '';
    let last: PublishingState | null = null;
    let selection = '';
    let write: Apply;
    const apply: Apply = (change) => write(change);
    // A definition's row, by its document and name, stays while its field edits the same
    // expression, its summary brought up to date.
    const definitions = keyedRows<{ document: string; value: Value }>(list, {
        key: ({ document, value }) => `${document}\n${value.id}`,
        same: (was, now) =>
            was.value.expression === now.value.expression &&
            !!was.value.length === !!now.value.length,
        refresh(row, was, now) {
            if (was.value.spelled !== now.value.spelled || was.value.readers !== now.value.readers)
                row.firstElementChild!.replaceWith(summary(now.value));
        },
        make: ({ value }) => definition(value, apply),
    });
    // A field's row, by the binding it shows: a press on Use fixed value outlasts a reading that
    // still lists it, and goes with one that does not.
    const reads = keyedRows<Read>(fields, {
        key: (read) => JSON.stringify(read),
        make: (read) => readRow(read, apply),
    });
    return (document: string, graph: PublishingState | null, selected: string, change: Apply) => {
        write = change;
        if (owner === document && graph === last && selection === selected) return;
        owner = document;
        selection = selected;
        last = graph;
        definitions((graph?.values ?? []).map((value) => ({ document, value })));
        const bound = (graph?.bindings ?? [])
            .filter((b) => b.owner === selected)
            .map(({ field, spelled, start, value }) => ({
                document,
                owner: selected,
                field,
                name: graph?.values[value]?.id ?? 'a value function',
                spelled,
                start,
            }));
        reads(bound);
        setHidden(heading, !bound.length);
    };
}

export function sharedPanel(section: HTMLElement, resolve: (apply: boolean) => void) {
    section.classList.add('shared-values');
    const prompt = make('div', 'shared-values__prompt');
    prompt.dataset.test = 'shared-value.prompt';
    prompt.setAttribute('role', 'alert');
    const question = make('p');
    question.dataset.test = 'shared-value.prompt-text';
    const fix = make('button', undefined, 'Use fixed values and apply');
    fix.dataset.test = 'shared-value.fix';
    const keep = make('button', undefined, 'Keep the relationship');
    keep.dataset.test = 'shared-value.keep';
    fix.type = keep.type = 'button';
    tooltip(fix, 'Replace these fields with their exact values here, then apply the change');
    fix.addEventListener('click', () => resolve(true));
    keep.addEventListener('click', () => resolve(false));
    prompt.append(question, fix, keep);
    const heading = make('h3', undefined, 'This object reads');
    const fields = make('ul');
    fields.dataset.test = 'shared-value.fields';
    const list = make('ul');
    list.dataset.test = 'shared-value.list';
    const error = make('p');
    error.dataset.test = 'shared-value.error';
    error.setAttribute('role', 'status');
    section.append(prompt, heading, fields, make('h3', undefined, 'Shared values'), list, error);
    return {
        show: sharedValues(list, fields, heading),
        report(message: string) {
            if (error.textContent !== message) error.textContent = message;
        },
        ask(bound?: PublishingState['bindings'], graph?: PublishingState | null) {
            setHidden(prompt, !bound);
            if (!bound) return;
            const message = say('publishing.shared-prompt', {
                fields: bound
                    .map((b) =>
                        say('publishing.shared-field', {
                            field: b.field,
                            value: graph?.values[b.value]?.id ?? 'a value function',
                            spelled: b.spelled,
                        }),
                    )
                    .join(' and '),
            });
            if (question.textContent !== message) question.textContent = message;
        },
    };
}
