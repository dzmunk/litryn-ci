// The same authored dimensions and previews as Properties, also when the panel is closed.
import { make } from '../kit/dom';
import { compactField } from '../kit/field';
import type { InTextFacts } from '../properties/in_text_facts';
import { axes, dimensions, showDimensions, watchFree } from '../properties/in_text_geometry';
import type { UiContext } from './context';
import { toolbarOverflow } from './toolbar_overflow';

export function inTextToolbar(ui: UiContext) {
    const row = make('div', 'action-bar__geometry');
    let shown: InTextFacts | null = null;
    const fields = dimensions(
        (name, field, value) => {
            const target = shown;
            if (!target || bar.root.inert) return;
            const { key, owner } = target;
            void ui.commands
                .run('object.set-in-text', { document: owner.document, key, name, value }, true)
                .then((result) => {
                    if (result.kind === 'refused' && shown === target && field.value === value)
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
    const bar = toolbarOverflow(row);
    const stop = watchFree(ui, bar.root, fields, (facts) => {
        const changed = shown?.place !== facts?.place || shown?.size !== facts?.size;
        shown = facts;
        bar.root.hidden = !facts || (!facts.place && !facts.size);
        if (facts) showDimensions(facts, fields);
        if (changed) bar.fit();
    });
    return {
        root: bar.root,
        destroy() {
            stop();
            bar.destroy();
        },
    };
}
