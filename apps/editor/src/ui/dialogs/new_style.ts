// New Style from Preset… and New Style from Selection… (TEXT_COMPOSITION "Source scopes and
// checked edits"): a name and a starting set, Book body, Narrow column or Display heading, declare
// a new named style holding those values; or a name alone declares one holding the fields the
// caret's paragraph writes itself, based on its style, which the paragraph then takes. Either is
// one Undo step; the Edit Style dialog then shows the style.
import { button } from '../kit/button';
import { dialog } from '../kit/dialog';
import { textField } from '../kit/field';
import { selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';

const PRESETS = ['Book body', 'Narrow column', 'Display heading'].map((label, i) => ({
    value: String(i),
    label,
}));

interface NewStyle {
    readonly root: HTMLDialogElement;
    /** Opens it from a preset, or from the caret's paragraph. */
    open(fromSelection?: boolean): void;
}

export function createNewStyle(ui: UiContext): NewStyle {
    const name = textField({
        label: 'Name',
        test: 'new-style.name',
        value: 'BookBody',
        maxLength: 63,
    });
    const preset = selectField({ label: 'Start from', test: 'new-style.preset', choices: PRESETS });
    const create = button({ label: 'Create', variant: 'primary', test: 'new-style.create' });
    const frame = dialog({
        title: 'New Style from Preset',
        test: 'new-style.dialog',
        closeTest: 'new-style.close',
        body: [name.element, preset.element],
        actions: [create],
    });
    let fromSelection = false;
    create.addEventListener('click', () => {
        const document = ui.store.get().session.document;
        const style = name.control.value.trim();
        if (!document) return;
        frame.setError(null);
        const [command, arg] = fromSelection
            ? ['paragraph.new-style', { style, document }]
            : ['style.create', { name: style, preset: Number(preset.control.value), document }];
        void ui.commands.run(command, arg).then((outcome) => {
            if (outcome.kind === 'refused') return frame.setError(outcome.reason);
            if (outcome.kind !== 'ok') return;
            frame.close();
            void ui.commands.run('style.edit', style);
        });
    });
    const title = frame.element.querySelector('h2');
    return {
        root: frame.element,
        open(selection = false) {
            fromSelection = selection;
            preset.element.hidden = selection;
            if (title)
                title.textContent = selection
                    ? 'New Style from Selection'
                    : 'New Style from Preset';
            frame.open();
        },
    };
}
