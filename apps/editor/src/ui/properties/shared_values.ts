// The publishing graph's shared definitions and fields. Keep an unchanged definition's
// live input in place through a background read, including its draft, selection and focus.
import type { PublishingChange, PublishingState } from '../../protocol';
import './shared_values.css';
import { paintOf } from '../../edits/paint_values';
import { say } from '../../messages/say';
import { make, setHidden } from '../kit/dom';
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

function sharedValues(list: HTMLElement, fields: HTMLElement, heading: HTMLElement) {
    let owner = '';
    let last: PublishingState | null = null;
    let selection = '';
    let rows = new Map<string, { value: Value; row: HTMLElement }>();
    let write: Apply;
    const apply: Apply = (change) => write(change);
    return (document: string, graph: PublishingState | null, selected: string, change: Apply) => {
        write = change;
        if (owner === document && graph === last && selection === selected) return;
        selection = selected;
        last = graph;
        const next = new Map<string, { value: Value; row: HTMLElement }>();
        for (const v of graph?.values ?? []) {
            const kept = owner === document && rows.get(v.id);
            const same =
                kept &&
                kept.value.expression === v.expression &&
                !!kept.value.length === !!v.length;
            const row = same ? kept.row : definition(v, apply);
            if (same && (kept.value.spelled !== v.spelled || kept.value.readers !== v.readers))
                row.firstElementChild!.replaceWith(summary(v));
            next.set(v.id, { value: v, row });
        }
        for (const [id, old] of rows) if (old.row !== next.get(id)?.row) old.row.remove();
        let before = list.firstElementChild;
        for (const { row } of next.values()) {
            if (row !== before) list.insertBefore(row, before);
            before = row.nextElementSibling;
        }
        rows = next;
        owner = document;
        const reads = graph?.bindings.filter((b) => b.owner === selected) ?? [];
        if (reads.length || fields.firstChild)
            fields.replaceChildren(
                ...reads.map((b) => {
                    const row = make('li');
                    row.dataset.relationshipField = b.field;
                    const name = graph?.values[b.value]?.id ?? 'a value function';
                    const fix = make('button', undefined, 'Use fixed value');
                    fix.type = 'button';
                    fix.title = `Replace this field's expression with ${b.spelled}. Other readers keep the shared value.`;
                    fix.addEventListener('click', () => {
                        if (row.isConnected) change({ kind: 'value-fix', starts: [b.start] });
                    });
                    row.append(
                        make('span', undefined, `${b.field} reads ${name} = ${b.spelled}`),
                        fix,
                    );
                    return row;
                }),
            );
        setHidden(heading, !reads.length);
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
    fix.title = 'Replace these fields with their exact values here, then apply the change';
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
