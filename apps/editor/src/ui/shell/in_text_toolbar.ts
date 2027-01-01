// The same authored dimensions, previews, alignment and text wrap as Properties, also when the panel
// is closed.
import { make } from '../kit/dom';
import { compactField } from '../kit/field';
import type { InTextFacts } from '../properties/in_text_facts';
import { axes, dimensions, showDimensions, watchFree } from '../properties/in_text_geometry';
import { alignmentButtons } from '../properties/alignment_buttons';
import type { UiContext } from './context';
import { showVerb, verbButton } from './text_toolbar';
import { toolbarOverflow } from './toolbar_overflow';
import { wrapTools } from './wrap_tools';

/** Where the object stands across its column, or in a line its paragraph's text, as the Text
 * toolbar's buttons and keys align a paragraph. One free or in a margin takes none. */
function alignButtons(ui: UiContext) {
    const root = make('div', 'text-toolbar__group');
    const buttons = alignmentButtons.slice(0, 3).map(({ name, icon }) => {
        const id = `type.align-${name}`;
        const b = verbButton(ui, { id, icon, test: 'selection.align' });
        b.dataset.testKey = name;
        root.append(b);
        return { name, id, b };
    });
    return {
        root,
        show(facts: InTextFacts | null) {
            const inLine = facts?.anchor === 'inline';
            root.hidden = !facts || (!facts.apart && !inLine);
            for (const { name, id, b } of buttons) {
                showVerb(ui, id, b, ui.store.get());
                const now = facts?.apart && (facts.written.align ?? facts.align);
                b.setAttribute('aria-pressed', String(now === name));
            }
        },
    };
}

/** The place and size of the object `shown` gives, each field on `row`. */
function lengthFields(ui: UiContext, row: HTMLElement, shown: () => InTextFacts | null) {
    const fields = dimensions(
        (name, field, value) => {
            const target = shown();
            if (!target) return;
            const { key, owner } = target;
            void ui.commands
                .run('object.set-in-text', { document: owner.document, key, name, value }, true)
                .then((result) => {
                    if (result.kind === 'refused' && shown() === target && field.value === value)
                        field.value = target.written[name] ?? '';
                });
        },
        {
            x: { test: 'selection.x' },
            y: { test: 'selection.y' },
            width: { test: 'selection.width' },
            height: { test: 'selection.height' },
        },
    );
    for (const axis of axes) {
        const field = fields[axis];
        compactField(field, axis.charAt(0).toUpperCase());
        field.element.classList.add('action-bar__length');
        row.append(field.element);
    }
    return fields;
}

export function inTextToolbar(ui: UiContext) {
    const row = make('div', 'action-bar__geometry');
    let shown: InTextFacts | null = null;
    const fields = lengthFields(ui, row, () => shown);
    const aligns = alignButtons(ui);
    row.append(aligns.root);
    let refit = () => {};
    const wrap = wrapTools(
        ui,
        'in-text',
        {
            wrap: { test: 'selection.wrap' },
            side: { test: 'selection.wrap-side' },
            gap: { test: 'selection.wrap-gap' },
        },
        () => refit(),
    );
    row.append(...wrap.elements);
    const bar = toolbarOverflow(row);
    refit = () => {
        bar.root.hidden =
            !(shown && (shown.place || shown.size)) && aligns.root.hidden && !wrap.shown;
        bar.refit();
    };
    const stop = watchFree(ui, bar.root, fields, (facts) => {
        shown = facts;
        if (facts) showDimensions(facts, fields);
        aligns.show(facts);
        refit();
    });
    return {
        root: bar.root,
        destroy() {
            stop();
            wrap.destroy();
            bar.destroy();
        },
    };
}
